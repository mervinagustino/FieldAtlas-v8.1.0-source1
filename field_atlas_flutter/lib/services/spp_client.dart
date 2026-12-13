import 'dart:async';

import 'package:bluetooth_serial_android/bluetooth_serial_android.dart';

import '../models/telemetry.dart';

const sppUuid = '00001101-0000-1000-8000-00805F9B34FB';

class SppClient {
  final _telemetry = StreamController<ScannerTelemetry>.broadcast();
  bool _connected = false;
  bool _reading = false;
  bool _disposed = false;
  String? _deviceAddress;

  Stream<ScannerTelemetry> get telemetry => _telemetry.stream;
  bool get isConnected => _connected;
  String? get deviceAddress => _deviceAddress;

  Future<List<Map<String, String>>> pairedDevices() async {
    final allowed = await FlutterBluetoothSerial.ensurePermissions();
    if (!allowed) {
      throw StateError(
        'Bluetooth permission denied. Allow Nearby devices/Bluetooth access in Android settings, then retry.',
      );
    }
    return FlutterBluetoothSerial.getPairedDevices();
  }

  Future<bool> connect(String address) async {
    if (_connected) await disconnect();
    final allowed = await FlutterBluetoothSerial.ensurePermissions();
    if (!allowed) {
      throw StateError(
        'Bluetooth permission denied. Allow Nearby devices/Bluetooth access in Android settings, then retry.',
      );
    }
    final ok = await FlutterBluetoothSerial.connect(
      address,
      uuid: sppUuid,
      timeoutMs: 12000,
    );
    _connected = ok;
    _deviceAddress = ok ? address : null;
    if (ok) unawaited(_readLoop());
    return ok;
  }

  Future<void> _readLoop() async {
    if (_reading) return;
    _reading = true;
    var lastValidTelemetry = DateTime.now();
    try {
      while (_connected && !_disposed) {
        final line = await FlutterBluetoothSerial.readLine('\n');
        if (!_connected || _disposed) break;
        if (line == null || line.trim().isEmpty) {
          if (DateTime.now().difference(lastValidTelemetry) >
              const Duration(seconds: 3)) {
            throw StateError(
              'No valid firmware telemetry received over SPP for 3 seconds. Check that FieldAtlas-v8 firmware is running and sending JSON lines.',
            );
          }
          await Future<void>.delayed(const Duration(milliseconds: 30));
          continue;
        }
        final state = ScannerTelemetry.tryParse(line.trim());
        if (state != null) {
          lastValidTelemetry = DateTime.now();
          if (!_telemetry.isClosed) _telemetry.add(state);
        } else if (DateTime.now().difference(lastValidTelemetry) >
            const Duration(seconds: 3)) {
          throw StateError(
            'No valid firmware telemetry received over SPP for 3 seconds. Check that FieldAtlas-v8 firmware is running and sending JSON lines.',
          );
        }
      }
    } catch (error, stack) {
      if (!_telemetry.isClosed) _telemetry.addError(error, stack);
      _connected = false;
      _deviceAddress = null;
    } finally {
      _reading = false;
    }
  }

  Future<void> ping() => _write('PING');

  Future<void> setScanMode(String mode) {
    final wireMode = switch (mode) {
      'STANDARD' => 'STANDARD',
      'MANUAL_MAG' => 'MANUAL',
      _ => throw ArgumentError.value(mode, 'mode', 'unsupported scan mode'),
    };
    return _write('SET_SCAN_MODE=$wireMode');
  }

  Future<void> startManualScan() => _write('SCAN_START');
  Future<void> stopManualScan() => _write('SCAN_STOP');

  Future<void> setGain(double value) {
    if (!value.isFinite || value < 0.25 || value > 8) {
      throw ArgumentError.value(value, 'gain', 'must be between 0.25 and 8.00');
    }
    return _write('SET_GAIN=${value.toStringAsFixed(2)}');
  }

  Future<void> setThreshold(int millivolts) {
    if (millivolts < 1 || millivolts > 3000) {
      throw RangeError.range(millivolts, 1, 3000, 'threshold');
    }
    return _write('SET_THRESHOLD=$millivolts');
  }

  Future<void> _write(String command) async {
    if (!_connected) {
      throw StateError('Connect to the ESP32 before sending commands.');
    }
    await FlutterBluetoothSerial.write('$command\n');
  }

  Future<void> disconnect() async {
    _connected = false;
    _deviceAddress = null;
    try {
      await FlutterBluetoothSerial.disconnect();
    } catch (_) {
      // Disconnect is idempotent from the app's point of view.
    }
  }

  Future<void> dispose() async {
    _disposed = true;
    await disconnect();
    await _telemetry.close();
  }
}
