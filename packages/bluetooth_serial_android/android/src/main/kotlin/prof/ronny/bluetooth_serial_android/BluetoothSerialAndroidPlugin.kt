package prof.ronny.bluetooth_serial_android

import android.Manifest
import android.app.Activity
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothSocket
import android.content.Context
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import androidx.annotation.NonNull
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityAware
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.PluginRegistry
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.SocketTimeoutException
import java.util.*
import kotlin.concurrent.thread

/** Plugin principal Bluetooth Serial Android */
class BluetoothSerialAndroidPlugin : FlutterPlugin, MethodChannel.MethodCallHandler, ActivityAware,
    PluginRegistry.RequestPermissionsResultListener {

    private lateinit var channel: MethodChannel
    private var context: Context? = null
    private var activity: Activity? = null
    private var activityBinding: ActivityPluginBinding? = null
    private var adapter: BluetoothAdapter? = null
    private var socket: BluetoothSocket? = null
    private var input: InputStream? = null
    private var output: OutputStream? = null
    private var readBuffer = StringBuilder()
    private val readTimeoutMs: Int = 350
    private var pendingPermissionResult: MethodChannel.Result? = null

    override fun onAttachedToEngine(@NonNull binding: FlutterPlugin.FlutterPluginBinding) {
        channel = MethodChannel(binding.binaryMessenger, "bluetooth_serial_android")
        channel.setMethodCallHandler(this)
        context = binding.applicationContext
        adapter = (context?.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
    }

    // ========================================================
    //                  MÉTODOS FLUTTER
    // ========================================================
    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "ensurePermissions" -> ensurePermissions(result)
            "getPairedDevices" -> getPairedDevices(result)
            "scanDevices" -> scanDevices(result)
            "connect" -> {
                val address = call.argument<String>("address")
                val uuidStr = call.argument<String>("uuid") ?: "00001101-0000-1000-8000-00805F9B34FB"
                connect(address, uuidStr, result)
            }
            "disconnect" -> {
                disconnect()
                result.success(true)
            }
            "write" -> {
                val message = call.argument<String>("message") ?: ""
                write(message, result)
            }
            "read" -> read(result)
            "readLine" -> {
                val delimiter = call.argument<String>("delimiter") ?: "\n"
                readLine(delimiter, result)
            }
            else -> result.notImplemented()
        }
    }

    // ========================================================
    //                  PERMISSÕES
    // ========================================================
    private fun ensurePermissions(result: MethodChannel.Result) {
        val act = activity
        val ctx = context
        if (act == null || ctx == null) {
            result.error("NO_ACTIVITY", "Activity não disponível", null)
            return
        }

        // The app only lists bonded devices and opens Classic RFCOMM sockets.
        // Android 12+ requires CONNECT; SCAN is also requested because connect
        // cancels active discovery. Location is unnecessary for this flow.
        // Android 11 and older use normal manifest Bluetooth permissions.
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            result.success(true)
            return
        }
        val requiredPermissions = listOf(
            Manifest.permission.BLUETOOTH_CONNECT,
            Manifest.permission.BLUETOOTH_SCAN
        )

        val missingPermissions = requiredPermissions.filter {
            ContextCompat.checkSelfPermission(ctx, it) != PackageManager.PERMISSION_GRANTED
        }

        if (missingPermissions.isEmpty()) {
            result.success(true)
            return
        }

        if (pendingPermissionResult != null) {
            result.error("PERMISSION_REQUEST_ACTIVE", "A Bluetooth permission request is already active", null)
            return
        }
        pendingPermissionResult = result
        ActivityCompat.requestPermissions(act, missingPermissions.toTypedArray(), 1001)
    }

    // ========================================================
    //                  LISTAR DISPOSITIVOS PAREADOS
    // ========================================================
    private fun getPairedDevices(result: MethodChannel.Result) {
        if (adapter == null) {
            result.error("NO_ADAPTER", "Bluetooth não suportado", null)
            return
        }

        val devices = adapter!!.bondedDevices.map {
            mapOf("name" to (it.name ?: "Desconhecido"), "address" to it.address)
        }
        result.success(devices)
    }

    // ========================================================
    //                  BUSCAR DISPOSITIVOS (SCAN)
    // ========================================================
    private fun scanDevices(result: MethodChannel.Result) {
        val ctx = context ?: return result.error("NO_CONTEXT", "Contexto ausente", null)
        val act = activity ?: return result.error("NO_ACTIVITY", "Activity ausente", null)
        val adapter = adapter ?: return result.error("NO_ADAPTER", "Bluetooth não suportado", null)

        val hasScan = ContextCompat.checkSelfPermission(ctx, Manifest.permission.BLUETOOTH_SCAN) ==
                PackageManager.PERMISSION_GRANTED
        val hasLoc = ContextCompat.checkSelfPermission(ctx, Manifest.permission.ACCESS_FINE_LOCATION) ==
                PackageManager.PERMISSION_GRANTED

        if (!hasScan || !hasLoc) {
            ActivityCompat.requestPermissions(
                act,
                arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.ACCESS_FINE_LOCATION),
                1001
            )
            result.error("NO_PERMISSION", "Permissões não concedidas", null)
            return
        }

        val devicesFound = mutableListOf<Map<String, String>>()

        val receiver = object : android.content.BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: android.content.Intent?) {
                val action = intent?.action
                if (BluetoothDevice.ACTION_FOUND == action) {
                    val device: BluetoothDevice? =
                        intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
                    if (device != null) {
                        val map = mapOf(
                            "name" to (device.name ?: "Desconhecido"),
                            "address" to device.address
                        )
                        if (!devicesFound.any { it["address"] == device.address }) {
                            devicesFound.add(map)
                            channel.invokeMethod("onDeviceFound", map)
                        }
                    }
                } else if (BluetoothAdapter.ACTION_DISCOVERY_FINISHED == action) {
                    ctx.unregisterReceiver(this)
                    result.success(devicesFound)
                }
            }
        }

        val filter = IntentFilter()
        filter.addAction(BluetoothDevice.ACTION_FOUND)
        filter.addAction(BluetoothAdapter.ACTION_DISCOVERY_FINISHED)
        ctx.registerReceiver(receiver, filter)

        if (adapter.isDiscovering) adapter.cancelDiscovery()
        val started = adapter.startDiscovery()
        if (!started) {
            ctx.unregisterReceiver(receiver)
            result.error("DISCOVERY_FAILED", "Não foi possível iniciar o scan", null)
        }
    }

    // ========================================================
    //                  CONECTAR A UM DISPOSITIVO
    // ========================================================
    private fun connect(address: String?, uuidStr: String, result: MethodChannel.Result) {
        if (address == null) {
            result.error("INVALID_ADDRESS", "Endereço Bluetooth inválido", null)
            return
        }

        thread {
            try {
                val device: BluetoothDevice = adapter?.getRemoteDevice(address)
                    ?: throw IOException("Bluetooth device is unavailable")
                val uuid = UUID.fromString(uuidStr)

                socket = device.createRfcommSocketToServiceRecord(uuid)
                adapter?.cancelDiscovery()
                socket?.connect()

                input = socket?.inputStream
                output = socket?.outputStream

                activity?.runOnUiThread { result.success(true) }
            } catch (e: Exception) {
                try { socket?.close() } catch (_: IOException) { }
                socket = null
                input = null
                output = null
                activity?.runOnUiThread { result.error("CONNECTION_FAILED", e.message, null) }
            }
        }
    }

    // ========================================================
    //                  DESCONECTAR
    // ========================================================
    private fun disconnect() {
        try { input?.close() } catch (_: IOException) { }
        try { output?.close() } catch (_: IOException) { }
        try { socket?.close() } catch (_: IOException) { }
        readBuffer.clear()
        input = null
        output = null
        socket = null
    }

    // ========================================================
    //                  ESCRITA (ASSÍNCRONA)
    // ========================================================
    private fun write(message: String, result: MethodChannel.Result) {
        thread {
            try {
                val stream = output ?: throw IOException("No active Bluetooth SPP connection")
                stream.write(message.toByteArray(Charsets.UTF_8))
                stream.flush()
                activity?.runOnUiThread { result.success(true) }
            } catch (e: Exception) {
                activity?.runOnUiThread { result.error("WRITE_ERROR", e.message, null) }
            }
        }
    }

    // ========================================================
    //                  LEITURA (ASSÍNCRONA)
    // ========================================================
    private fun read(result: MethodChannel.Result) {
        thread {
            try {
                val buffer = ByteArray(1024)
                val start = System.currentTimeMillis()
                while (System.currentTimeMillis() - start < readTimeoutMs) {
                    val available = input?.available() ?: 0
                    if (available > 0) {
                        val bytesRead = input!!.read(buffer, 0, minOf(available, buffer.size))
                        if (bytesRead <= 0) throw IOException("Bluetooth SPP stream closed")
                        val data = String(buffer, 0, bytesRead)
                        activity?.runOnUiThread { result.success(data) }
                        return@thread
                    }
                    Thread.sleep(10)
                }
                activity?.runOnUiThread { result.success(null) } // timeout sem dados
            } catch (e: IOException) {
                activity?.runOnUiThread { result.error("READ_ERROR", e.message, null) }
            }
        }
    }

    // ========================================================
    //                  LEITURA POR LINHA (ASSÍNCRONA)
    // ========================================================
    private fun readLine(delimiter: String, result: MethodChannel.Result) {
        thread {
            try {
                val buffer = ByteArray(256)
                val start = System.currentTimeMillis()

                while (System.currentTimeMillis() - start < readTimeoutMs) {
                    val available = input?.available() ?: 0
                    if (available > 0) {
                        val bytesRead = input!!.read(buffer, 0, minOf(available, buffer.size))
                        if (bytesRead <= 0) throw IOException("Bluetooth SPP stream closed")
                        val chunk = String(buffer, 0, bytesRead)
                        readBuffer.append(chunk)

                        val index = readBuffer.indexOf(delimiter)
                        if (index != -1) {
                            val line = readBuffer.substring(0, index)
                            readBuffer.delete(0, index + delimiter.length)
                            activity?.runOnUiThread { result.success(line) }
                            return@thread
                        }
                    }
                    Thread.sleep(10)
                }

                activity?.runOnUiThread { result.success(null) } // timeout sem linha completa

            } catch (e: SocketTimeoutException) {
                activity?.runOnUiThread { result.success(null) }
            } catch (e: Exception) {
                activity?.runOnUiThread { result.error("READLINE_ERROR", e.message, null) }
            }
        }
    }

    // ========================================================
    //                  GERENCIAMENTO DE ACTIVITY
    // ========================================================
    override fun onAttachedToActivity(binding: ActivityPluginBinding) {
        activity = binding.activity
        activityBinding = binding
        binding.addRequestPermissionsResultListener(this)
    }

    override fun onDetachedFromActivityForConfigChanges() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        activity = null
    }

    override fun onReattachedToActivityForConfigChanges(binding: ActivityPluginBinding) {
        activity = binding.activity
        activityBinding = binding
        binding.addRequestPermissionsResultListener(this)
    }

    override fun onDetachedFromActivity() {
        activityBinding?.removeRequestPermissionsResultListener(this)
        activityBinding = null
        pendingPermissionResult?.error("NO_ACTIVITY", "Activity detached before Bluetooth permission completed", null)
        pendingPermissionResult = null
        activity = null
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ): Boolean {
        if (requestCode != 1001) return false
        val granted = grantResults.isNotEmpty() &&
            grantResults.all { it == PackageManager.PERMISSION_GRANTED }
        val pending = pendingPermissionResult
        pendingPermissionResult = null
        pending?.success(granted)
        return true
    }

    override fun onDetachedFromEngine(@NonNull binding: FlutterPlugin.FlutterPluginBinding) {
        channel.setMethodCallHandler(null)
    }
}
