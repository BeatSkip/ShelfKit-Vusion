package dev.shelfkit.portable.ui

import android.bluetooth.BluetoothAdapter
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.SuggestionChip
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.LocalLifecycleOwner
import dev.shelfkit.portable.Mode
import dev.shelfkit.portable.PortableViewModel
import dev.shelfkit.portable.SendState
import dev.shelfkit.portable.ble.BlePermissions
import dev.shelfkit.portable.ble.NearbyTag
import dev.shelfkit.portable.core.TagInfo

private class Preset(val headline: String, val detail: String, val ground: Ground)

private val PRESETS = listOf(
    Preset("In a meeting", "Back at 15:30", Ground.RED),
    Preset("Come on in", "", Ground.WHITE),
    Preset("On a call", "Please wait a moment", Ground.RED),
    Preset("Focus time", "Message me instead", Ground.BLACK),
    Preset("Out for lunch", "Back at 13:00", Ground.YELLOW),
    Preset("Not in today", "", Ground.WHITE),
)

@Composable
fun PortableScreen(model: PortableViewModel) {
    val send by model.send.collectAsState()
    val view = LocalView.current
    DisposableEffect(send.busy) {               // a sleeping phone could drop the transfer
        view.keepScreenOn = send.busy
        onDispose { view.keepScreenOn = false }
    }
    Scaffold(bottomBar = { SendBar(model, send) }) { insets ->
        Box(Modifier.padding(insets).fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
            Column(
                Modifier.widthIn(max = 640.dp).verticalScroll(rememberScrollState())
                    .padding(horizontal = 20.dp, vertical = 12.dp),
                verticalArrangement = Arrangement.spacedBy(20.dp),
            ) {
                TagRow(model, send.busy)
                TagPreview(model)
                Editor(model)
            }
        }
    }
}

/* ── which tag ──────────────────────────────────────────────────────────── */

private fun signal(rssi: Int) = when {
    rssi > -60 -> "Very close"
    rssi > -80 -> "Nearby"
    else -> "Weak signal"
}

private fun measured(info: TagInfo) =
    "Battery %.2f V, %d °C, firmware %s".format(info.millivolts / 1000f, info.celsius, info.firmware)

private class RowContent(val title: String, val detail: String, val action: String?, val onAction: () -> Unit)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun TagRow(model: PortableViewModel, busy: Boolean) {
    val context = LocalContext.current
    val activity = LocalActivity.current
    var granted by remember { mutableStateOf(BlePermissions.granted(context)) }
    var on by remember { mutableStateOf(BlePermissions.bluetoothOn(context)) }
    var refused by remember { mutableStateOf(false) }
    var picking by remember { mutableStateOf(false) }
    val tags by model.tags.collectAsState()
    val tag by model.tag.collectAsState()
    val name by model.chosenName.collectAsState()
    val info by model.info.collectAsState()
    val problem by model.scanProblem.collectAsState()

    fun refresh() {
        granted = BlePermissions.granted(context)
        on = BlePermissions.bluetoothOn(context)
        model.startScan()
    }
    LifecycleResumeEffect(Unit) {
        refresh()
        onPauseOrDispose { }
    }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { result ->
        // refused for good: Android no longer shows the question, only the settings page helps
        refused = result.values.any { !it } &&
            BlePermissions.needed.none { activity?.shouldShowRequestPermissionRationale(it) == true }
        refresh()
    }
    val enable = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { refresh() }

    val heard = tag
    val pick = if (tags.isEmpty()) null else "Change"
    val content = when {
        !granted -> RowContent(
            "Find your tag",
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) "The app needs Bluetooth to reach it."
            else "This Android version needs the location permission for Bluetooth scanning.",
            if (refused) "Settings" else "Allow",
        ) {
            if (refused) {
                val page = Uri.fromParts("package", context.packageName, null)
                context.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, page))
            } else {
                ask.launch(BlePermissions.needed)
            }
        }
        !on -> RowContent("Bluetooth is off", "Turn it on to reach your tag.", "Turn on") {
            enable.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
        }
        heard != null -> RowContent(heard.advert.name, info?.let(::measured) ?: signal(heard.rssi), pick) { picking = true }
        else -> RowContent(
            name ?: "Looking for tags",
            problem ?: if (name != null) "Looking for it. Hold the phone close."
            else "Hold the phone close to a tag with the portable firmware.",
            pick,
        ) { picking = true }
    }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Column(Modifier.weight(1f)) {
            Text(content.title, style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.Bold)
            Text(content.detail, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        content.action?.let { OutlinedButton(onClick = content.onAction, enabled = !busy) { Text(it) } }
    }
    if (picking) {
        ModalBottomSheet(onDismissRequest = { picking = false }) {
            TagList(tags.values.sortedByDescending { it.rssi }) {
                model.choose(it)
                picking = false
            }
        }
    }
}

@Composable
private fun TagList(tags: List<NearbyTag>, onPick: (NearbyTag) -> Unit) {
    Column(Modifier.navigationBarsPadding().verticalScroll(rememberScrollState()).padding(bottom = 16.dp)) {
        Text("Tags nearby", Modifier.padding(horizontal = 24.dp, vertical = 8.dp), style = MaterialTheme.typography.titleMedium)
        tags.forEach { tag ->
            HorizontalDivider()
            Row(
                Modifier.fillMaxWidth().clickable { onPick(tag) }.heightIn(min = 60.dp).padding(horizontal = 24.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(tag.advert.name, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
                Text(signal(tag.rssi), color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}

/* ── what it will show ──────────────────────────────────────────────────── */

@Composable
private fun TagPreview(model: PortableViewModel) {
    val picture by model.picture.collectAsState()
    val mode by model.mode.collectAsState()
    Surface(                                    // the tag's plastic frame
        shape = RoundedCornerShape(14.dp),
        color = Color(0xFFFCFDFA),
        shadowElevation = 3.dp,
        border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
    ) {
        Box(
            Modifier.padding(start = 12.dp, end = 12.dp, top = 12.dp, bottom = 20.dp).fillMaxWidth()
                .aspectRatio(800f / 480f).background(Color(0xFFE8E9E3)),
            contentAlignment = Alignment.Center,
        ) {
            val shown = picture
            if (shown != null) {
                Image(
                    remember(shown) { shown.preview.asImageBitmap() },
                    contentDescription = "Preview of the tag",
                    modifier = Modifier.fillMaxWidth().aspectRatio(800f / 480f),
                )
            } else if (mode == Mode.PHOTO) {
                Text("Choose a photo below", color = Color(0xFF55584F))
            }
        }
    }
}

/* ── editing it ─────────────────────────────────────────────────────────── */

@Composable
private fun <T> Choice(options: List<Pair<T, String>>, selected: T, onSelect: (T) -> Unit) {
    SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
        options.forEachIndexed { i, (value, label) ->
            SegmentedButton(
                selected = value == selected,
                onClick = { onSelect(value) },
                shape = SegmentedButtonDefaults.itemShape(i, options.size),
                icon = {},
            ) { Text(label) }
        }
    }
}

@Composable
private fun Editor(model: PortableViewModel) {
    val mode by model.mode.collectAsState()
    Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
        Choice(listOf(Mode.SIGN to "Sign", Mode.PHOTO to "Photo"), mode) { model.mode.value = it }
        if (mode == Mode.SIGN) SignEditor(model) else PhotoEditor(model)
    }
}

@Composable
private fun SignEditor(model: PortableViewModel) {
    val sign by model.sign.collectAsState()
    Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        PRESETS.forEach { p ->
            SuggestionChip(
                onClick = { model.editSign { it.copy(headline = p.headline, detail = p.detail, ground = p.ground) } },
                label = { Text(p.headline) },
            )
        }
    }
    val sentence = KeyboardOptions(capitalization = KeyboardCapitalization.Sentences)
    OutlinedTextField(
        sign.headline, { v -> model.editSign { it.copy(headline = v) } }, Modifier.fillMaxWidth(),
        label = { Text("Message") }, keyboardOptions = sentence, maxLines = 3,
    )
    OutlinedTextField(
        sign.detail, { v -> model.editSign { it.copy(detail = v) } }, Modifier.fillMaxWidth(),
        label = { Text("Second line") }, keyboardOptions = sentence, maxLines = 2,
    )
    OutlinedTextField(
        sign.name, { v -> model.editSign { it.copy(name = v) } }, Modifier.fillMaxWidth(),
        label = { Text("Name or room, at the top") }, singleLine = true,
        keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.Words),
    )
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Ground.entries.forEach { g ->
            val ring = if (g == sign.ground) MaterialTheme.colorScheme.onSurface else Color.Transparent
            Box(
                Modifier.size(48.dp).clip(CircleShape)
                    .selectable(g == sign.ground, role = Role.RadioButton) { model.editSign { it.copy(ground = g) } }
                    .semantics { contentDescription = "${g.label} background" }
                    .border(2.dp, ring, CircleShape).padding(5.dp)
                    .background(Color(SignRenderer.inkColor(g)), CircleShape)
                    .border(1.dp, MaterialTheme.colorScheme.outline, CircleShape),
            )
        }
    }
}

@Composable
private fun PhotoEditor(model: PortableViewModel) {
    val photo by model.photo.collectAsState()
    val fit by model.fit.collectAsState()
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        uri?.let(model::openPhoto)
    }
    OutlinedButton(
        onClick = { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) },
        modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp),
    ) { Text(if (photo != null) "Choose another photo" else "Choose a photo") }
    if (photo != null) Choice(Fit.entries.map { it to it.label }, fit) { model.fit.value = it }
}

/* ── sending it ─────────────────────────────────────────────────────────── */

@Composable
private fun SendBar(model: PortableViewModel, send: SendState) {
    val tag by model.tag.collectAsState()
    val picture by model.picture.collectAsState()
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    Surface(color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(
            Modifier.fillMaxWidth().navigationBarsPadding().imePadding().padding(horizontal = 20.dp, vertical = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            val bar = Modifier.widthIn(max = 600.dp).fillMaxWidth()
            val text = when (send) {
                SendState.Idle -> null
                SendState.Connecting -> "Connecting"
                is SendState.Sending -> "Sending, ${(send.progress * 100).toInt()}%"
                SendState.Drawing -> "The tag is drawing. This takes about 20 seconds."
                SendState.Done -> "Your tag is up to date."
                is SendState.Failed -> send.reason
            }
            if (text != null) {
                Row(bar, verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        text, Modifier.weight(1f).semantics { liveRegion = LiveRegionMode.Polite },
                        color = if (send is SendState.Failed) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
                    )
                    if (!send.busy) TextButton({ model.send.value = SendState.Idle }) { Text("Dismiss") }
                }
            }
            if (send is SendState.Sending) LinearProgressIndicator({ send.progress }, bar)
            else if (send.busy) LinearProgressIndicator(bar)
            Button(
                onClick = { model.sendPicture { lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED) } },
                enabled = tag != null && picture != null && !send.busy,
                modifier = bar.heightIn(min = 52.dp),
            ) { Text("Send to tag", style = MaterialTheme.typography.titleMedium) }
        }
    }
}
