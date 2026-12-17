package dev.shelfkit.portable.ble

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.ParcelUuid
import dev.shelfkit.portable.core.Protocol
import dev.shelfkit.portable.core.TagAdvert
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow

object BlePermissions {
    val needed: Array<String> =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }

    fun granted(context: Context) =
        needed.all { context.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    fun bluetoothOn(context: Context) =
        context.getSystemService(BluetoothManager::class.java)?.adapter?.isEnabled == true
}

class NearbyTag(val device: BluetoothDevice, val advert: TagAdvert, val rssi: Int)

/** Every advertisement of a ShelfKit tag, for as long as it is collected. */
@SuppressLint("MissingPermission")      // the caller checks BlePermissions first
fun scanForTags(context: Context): Flow<NearbyTag> = callbackFlow {
    val scanner = context.getSystemService(BluetoothManager::class.java)?.adapter?.bluetoothLeScanner
    if (scanner == null) {
        close()
        return@callbackFlow
    }
    val callback = object : ScanCallback() {
        override fun onScanResult(type: Int, result: ScanResult) {
            val data = result.scanRecord?.getManufacturerSpecificData(Protocol.COMPANY_ID)
            val advert = TagAdvert.parse(data) ?: return
            trySend(NearbyTag(result.device, advert, result.rssi))
        }

        override fun onScanFailed(errorCode: Int) {
            close(LinkException("Scanning failed (code $errorCode)"))
        }
    }
    val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(Protocol.SERVICE)).build()
    val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
    scanner.startScan(listOf(filter), settings, callback)
    awaitClose { runCatching { scanner.stopScan(callback) } }
}
