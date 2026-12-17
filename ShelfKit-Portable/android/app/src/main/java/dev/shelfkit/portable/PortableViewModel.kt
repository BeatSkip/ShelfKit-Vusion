package dev.shelfkit.portable

import android.app.Application
import android.content.Context
import android.graphics.Bitmap
import android.net.Uri
import android.util.Log
import androidx.core.content.edit
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import dev.shelfkit.portable.ble.BlePermissions
import dev.shelfkit.portable.ble.LinkException
import dev.shelfkit.portable.ble.NearbyTag
import dev.shelfkit.portable.ble.TagLink
import dev.shelfkit.portable.ble.scanForTags
import dev.shelfkit.portable.core.Panel
import dev.shelfkit.portable.core.Protocol
import dev.shelfkit.portable.core.Quantizer
import dev.shelfkit.portable.core.TagInfo
import dev.shelfkit.portable.core.TagStatus
import dev.shelfkit.portable.ui.Fit
import dev.shelfkit.portable.ui.Ground
import dev.shelfkit.portable.ui.Sign
import dev.shelfkit.portable.ui.SignRenderer
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.flow.mapLatest
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

enum class Mode { SIGN, PHOTO }

class Picture(val codes: ByteArray, val preview: Bitmap)

sealed interface SendState {
    data object Idle : SendState
    data object Connecting : SendState
    data class Sending(val progress: Float) : SendState
    data object Drawing : SendState
    data object Done : SendState
    data class Failed(val reason: String) : SendState

    val busy get() = this is Connecting || this is Sending || this is Drawing
}

private data class Content(val mode: Mode, val sign: Sign, val photo: Bitmap?, val fit: Fit)

@OptIn(ExperimentalCoroutinesApi::class)
class PortableViewModel(app: Application) : AndroidViewModel(app) {
    private val prefs = app.getSharedPreferences("portable", Context.MODE_PRIVATE)

    val mode = MutableStateFlow(Mode.SIGN)
    val fit = MutableStateFlow(Fit.FILL)
    val sign = MutableStateFlow(
        Sign(
            name = prefs.getString("name", "")!!,
            headline = prefs.getString("headline", "In a meeting")!!,
            detail = prefs.getString("detail", "Back at 15:30")!!,
            ground = Ground.entries.getOrElse(prefs.getInt("ground", Ground.RED.ordinal)) { Ground.RED },
        ),
    )
    val photo = MutableStateFlow<Bitmap?>(null)

    /** What the tag will show; null while there is no photo yet. */
    val picture: StateFlow<Picture?> = combine(mode, sign, photo, fit, ::Content)
        .mapLatest { c ->
            val bitmap = when (c.mode) {
                Mode.SIGN -> SignRenderer.sign(c.sign)
                Mode.PHOTO -> c.photo?.let { SignRenderer.photo(it, c.fit) } ?: return@mapLatest null
            }
            val codes = Quantizer.quantize(SignRenderer.pixels(bitmap), dither = c.mode == Mode.PHOTO)
            Picture(codes, SignRenderer.preview(codes))
        }
        .flowOn(Dispatchers.Default)
        .stateIn(viewModelScope, SharingStarted.Eagerly, null)

    /** Every tag heard since the app started, by address. */
    val tags = MutableStateFlow<Map<String, NearbyTag>>(emptyMap())
    private val chosen = MutableStateFlow(prefs.getString("tag", null))

    /** The tag that was chosen, once it is heard; without a choice, the strongest one. */
    val tag: StateFlow<NearbyTag?> = combine(tags, chosen) { all, address ->
        if (address != null) all[address] else all.values.maxByOrNull { it.rssi }
    }.stateIn(viewModelScope, SharingStarted.Eagerly, null)

    /** Name of the remembered tag, shown while it is out of range. */
    val chosenName = MutableStateFlow(prefs.getString("tagName", null))

    val info = MutableStateFlow<TagInfo?>(null)
    val send = MutableStateFlow<SendState>(SendState.Idle)
    val scanProblem = MutableStateFlow<String?>(null)
    private var scanJob: Job? = null

    init {
        viewModelScope.launch {         // "up to date" ends with the next change
            picture.collect { if (send.value == SendState.Done) send.value = SendState.Idle }
        }
    }

    fun startScan() {
        val context = getApplication<Application>()
        if (scanJob?.isActive == true || send.value.busy) return
        if (!BlePermissions.granted(context) || !BlePermissions.bluetoothOn(context)) return
        scanProblem.value = null
        scanJob = viewModelScope.launch {
            try {
                scanForTags(context).collect { found -> tags.update { it + (found.device.address to found) } }
            } catch (e: LinkException) {
                scanProblem.value = e.message
            }
        }
    }

    fun stopScan() {
        scanJob?.cancel()
        scanJob = null
    }

    fun choose(tag: NearbyTag) {
        if (chosen.value != tag.device.address) info.value = null
        chosen.value = tag.device.address
        chosenName.value = tag.advert.name
        prefs.edit {
            putString("tag", tag.device.address)
            putString("tagName", tag.advert.name)
        }
    }

    fun editSign(change: (Sign) -> Sign) {
        val s = change(sign.value)
        sign.value = s
        prefs.edit {
            putString("name", s.name)
            putString("headline", s.headline)
            putString("detail", s.detail)
            putInt("ground", s.ground.ordinal)
        }
    }

    fun openPhoto(uri: Uri) {
        viewModelScope.launch {
            val loaded = withContext(Dispatchers.IO) {
                runCatching { SignRenderer.loadPhoto(getApplication(), uri) }
                    .onFailure { Log.w("Portable", "cannot open $uri", it) }.getOrNull()
            }
            if (loaded != null) {
                photo.value = loaded
                mode.value = Mode.PHOTO
            } else if (!send.value.busy) {
                send.value = SendState.Failed("That photo could not be opened.")
            }
        }
    }

    /** @param inView whether the app is still on screen, so that scanning may resume afterwards */
    fun sendPicture(inView: () -> Boolean) {
        val target = tag.value ?: return
        val picture = picture.value ?: return
        if (send.value.busy) return
        choose(target)
        stopScan()                      // scanning and connecting at once makes both unreliable
        send.value = SendState.Connecting
        viewModelScope.launch {
            send.value = transfer(target, picture)
            if (inView()) startScan()
        }
    }

    private suspend fun transfer(target: NearbyTag, picture: Picture): SendState {
        val link = TagLink(getApplication(), target.device)
        return try {
            val tag = link.connect()
            info.value = tag
            if (tag.protocol != Protocol.VERSION) {
                return SendState.Failed("The tag's firmware and this app do not match. Update both.")
            }
            if (tag.width != Panel.WIDTH || tag.height != Panel.HEIGHT || tag.colours != 4) {
                return SendState.Failed("This app cannot draw for this tag's screen yet.")
            }
            val messages = withContext(Dispatchers.Default) {
                Protocol.imageMessages(picture.codes, tag.ecoMax, link.maxMessage)
            }
            send.value = SendState.Sending(0f)
            link.send(messages) { send.value = SendState.Sending(it) }
            send.value = SendState.Drawing
            when (link.awaitResult().result) {
                TagStatus.Result.SHOWN -> SendState.Done
                TagStatus.Result.PANEL_TIMEOUT -> SendState.Failed("The tag's screen did not finish drawing.")
                else -> SendState.Failed("The tag rejected the picture. Send it again.")
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: LinkException) {
            SendState.Failed("${e.message}. Hold the phone close and send it again.")
        } catch (_: SecurityException) {
            SendState.Failed("The app has no permission to use Bluetooth.")
        } finally {
            link.close()
        }
    }
}
