package dev.shelfkit.portable.ble

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.content.Context
import android.os.Build
import dev.shelfkit.portable.core.Protocol
import dev.shelfkit.portable.core.TagInfo
import dev.shelfkit.portable.core.TagStatus
import java.util.UUID
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeout

class LinkException(message: String) : Exception(message)

/**
 * One connection to one tag. Android allows a single GATT operation at a time, so every call
 * here waits for its callback before it returns; use it from one coroutine.
 */
@SuppressLint("MissingPermission")      // the caller checks BlePermissions first
class TagLink(private val context: Context, private val device: BluetoothDevice) {
    @Volatile private var gatt: BluetoothGatt? = null
    @Volatile private var operation: CompletableDeferred<ByteArray>? = null
    @Volatile private var mtu = 23
    private val status = MutableStateFlow<TagStatus?>(null)
    private val lost = MutableStateFlow(false)

    /** Longest message in one write. */
    val maxMessage get() = minOf(mtu, Protocol.MTU) - 3

    private inner class Callback : BluetoothGattCallback() {
        @Volatile var active = true         // false once a later attempt has replaced this one

        private fun done(code: Int, value: ByteArray = ByteArray(0)) {
            if (!active) return
            if (code == BluetoothGatt.GATT_SUCCESS) {
                operation?.complete(value)
            } else {
                operation?.completeExceptionally(LinkException("The tag did not answer (code $code)"))
            }
        }

        override fun onConnectionStateChange(g: BluetoothGatt, code: Int, state: Int) {
            if (!active) return
            if (state == BluetoothProfile.STATE_CONNECTED && code == BluetoothGatt.GATT_SUCCESS) {
                done(code)
            } else {
                lost.value = true
                operation?.completeExceptionally(LinkException("The connection was lost (code $code)"))
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, value: Int, code: Int) {
            if (active && code == BluetoothGatt.GATT_SUCCESS) mtu = value
            done(code)
        }

        override fun onServicesDiscovered(g: BluetoothGatt, code: Int) = done(code)

        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray, code: Int) =
            done(code, value)

        @Deprecated("Android 12 and older")
        @Suppress("DEPRECATION")
        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, code: Int) =
            done(code, c.value ?: ByteArray(0))

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, code: Int) = done(code)

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, code: Int) = done(code)

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (active && c.uuid == Protocol.STATUS) TagStatus.parse(value)?.let { status.value = it }
        }

        @Deprecated("Android 12 and older")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) =
            onCharacteristicChanged(g, c, c.value ?: ByteArray(0))
    }

    private var callback: Callback? = null

    /** Runs one GATT operation: [start] asks for it, the callback finishes it. */
    private suspend fun run(timeoutMs: Long, start: () -> Boolean): ByteArray {
        if (lost.value) throw LinkException("The connection was lost")
        val wait = CompletableDeferred<ByteArray>()
        operation = wait
        try {
            if (!start()) throw LinkException("Bluetooth refused the request")
            return withTimeout(timeoutMs) { wait.await() }
        } catch (_: TimeoutCancellationException) {
            throw LinkException("The tag did not answer in time")
        } finally {
            operation = null
        }
    }

    private fun characteristic(uuid: UUID): BluetoothGattCharacteristic =
        gatt?.getService(Protocol.SERVICE)?.getCharacteristic(uuid)
            ?: throw LinkException("This tag has no ShelfKit Portable firmware")

    /** Connects and reads what the tag is. Android's first attempt often fails, so it tries again. */
    suspend fun connect(): TagInfo {
        for (attempt in 1..3) {
            lost.value = false
            try {
                run(12_000) {
                    val cb = Callback().also { callback = it }
                    gatt = device.connectGatt(context, false, cb, BluetoothDevice.TRANSPORT_LE)
                    gatt != null
                }
                break
            } catch (e: LinkException) {
                close()
                if (attempt == 3) throw e
                delay(400)
            }
        }
        val g = gatt!!
        g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)
        run(5_000) { g.requestMtu(Protocol.MTU) }
        run(15_000) { g.discoverServices() }
        val info = TagInfo.parse(run(5_000) { g.readCharacteristic(characteristic(Protocol.INFO)) })
            ?: throw LinkException("The tag sent something this app does not understand")
        subscribe(g)
        return info
    }

    @Suppress("DEPRECATION")
    private suspend fun subscribe(g: BluetoothGatt) {
        val c = characteristic(Protocol.STATUS)
        val config = c.getDescriptor(Protocol.CLIENT_CONFIG)
            ?: throw LinkException("The tag cannot report its status")
        g.setCharacteristicNotification(c, true)
        val on = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        run(5_000) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                g.writeDescriptor(config, on) == BluetoothStatusCodes.SUCCESS
            } else {
                config.value = on
                g.writeDescriptor(config)
            }
        }
    }

    @Suppress("DEPRECATION")
    private suspend fun write(message: ByteArray) {
        val g = gatt ?: throw LinkException("Not connected")
        val c = characteristic(Protocol.MESSAGE)
        // "without response": the link layer still repeats lost packets and keeps the order
        val type = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        run(20_000) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                g.writeCharacteristic(c, message, type) == BluetoothStatusCodes.SUCCESS
            } else {
                c.writeType = type
                c.value = message
                g.writeCharacteristic(c)
            }
        }
    }

    private fun finished(s: TagStatus?) =
        s != null && s.phase == TagStatus.Phase.IDLE && s.result != TagStatus.Result.NONE

    /** Sends a picture; [onProgress] goes from 0 to 1. Stops early if the tag refuses it. */
    suspend fun send(messages: List<ByteArray>, onProgress: (Float) -> Unit) {
        status.value = null             // the tag only reports again about this picture
        messages.forEachIndexed { i, message ->
            if (finished(status.value)) return
            write(message)
            onProgress((i + 1f) / messages.size)
        }
    }

    /** Waits until the tag has drawn the picture (about 22 s), or says why not. */
    suspend fun awaitResult(): TagStatus = try {
        withTimeout(60_000) {
            combine(status, lost) { s, gone ->
                if (gone && !finished(s)) {
                    throw LinkException("The connection was lost before the tag said it was done")
                }
                s
            }.first { finished(it) }!!
        }
    } catch (_: TimeoutCancellationException) {
        throw LinkException("The tag did not say whether it drew the picture")
    }

    fun close() {
        callback?.active = false
        callback = null
        gatt?.let {
            it.disconnect()
            it.close()
        }
        gatt = null
    }
}
