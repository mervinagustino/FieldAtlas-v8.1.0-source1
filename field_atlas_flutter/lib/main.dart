// ignore_for_file: deprecated_member_use

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:share_plus/share_plus.dart';

import 'models/survey_repository.dart';
import 'models/telemetry.dart';
import 'services/spp_client.dart';
import 'widgets/field_painters.dart';

const _background = Color(0xFF0B1516);
const _panel = Color(0xFF142324);
const _teal = Color(0xFF42D6C3);
const _copper = Color(0xFFE39A62);

const _profiles = <({String name, String category, Color color})>[
  (name: 'Gold', category: 'NON-FERROUS', color: Color(0xFFFFD700)),
  (name: 'Silver', category: 'NON-FERROUS', color: Color(0xFFE0E6ED)),
  (name: 'Brass / Bronze', category: 'NON-FERROUS', color: Color(0xFFCD7F32)),
  (name: 'Copper', category: 'NON-FERROUS', color: Color(0xFFE87A3E)),
  (name: 'Platinum', category: 'NON-FERROUS', color: Color(0xFFA8DADC)),
  (name: 'Rhodium', category: 'NON-FERROUS', color: Color(0xFFC77DFF)),
  (name: 'Palladium', category: 'NON-FERROUS', color: Color(0xFF72EFDD)),
  (name: 'Iron', category: 'FERROUS', color: Color(0xFFFF3B30)),
  (name: 'Steel', category: 'FERROUS', color: Color(0xFFFF7A00)),
  (name: 'Nickel', category: 'FERROUS', color: Color(0xFFFFBE0B)),
  (name: 'Chromium', category: 'FERROUS', color: Color(0xFF4CC9F0)),
  (name: 'Sand dry', category: 'GROUND', color: Color(0xFFF4A261)),
  (name: 'Soil moist', category: 'GROUND', color: Color(0xFF2EC4B6)),
  (name: 'Void: water test', category: 'VOID TEST', color: Color(0xFF00B4D8)),
  (name: 'Void: air test', category: 'VOID TEST', color: Color(0xFFF1FAEE)),
  (name: 'Void: filled test', category: 'VOID TEST', color: Color(0xFFB5179E)),
];

void main() => runApp(const FieldAtlasApp());

class FieldAtlasApp extends StatelessWidget {
  const FieldAtlasApp({super.key});
  @override
  Widget build(BuildContext context) => MaterialApp(
    title: 'Field Atlas',
    debugShowCheckedModeBanner: false,
    theme: ThemeData(
      useMaterial3: true,
      brightness: Brightness.dark,
      scaffoldBackgroundColor: _background,
      colorScheme: ColorScheme.fromSeed(
        seedColor: _teal,
        brightness: Brightness.dark,
      ),
      sliderTheme: const SliderThemeData(
        showValueIndicator: ShowValueIndicator.onDrag,
      ),
    ),
    home: const ScannerHome(),
  );
}

class ScannerHome extends StatefulWidget {
  const ScannerHome({super.key});
  @override
  State<ScannerHome> createState() => _ScannerHomeState();
}

class _ScannerHomeState extends State<ScannerHome> {
  final _client = SppClient();
  final _repository = SurveyRepository();
  final _gridKey = GlobalKey();
  final List<double> _signalHistory = [];
  final List<double> _grid = List<double>.filled(64, 0);
  final List<bool> _occupied = List<bool>.filled(64, false);
  final List<Color?> _cellColors = List<Color?>.filled(64, null);
  double _surfaceRotationX = 0.72, _surfaceRotationY = -0.62;
  double _surfaceZoom = 1, _surfaceZoomStart = 1, _surfaceLastTwist = 0;
  final List<SurveySession> _sessions = [];
  StreamSubscription<ScannerTelemetry>? _telemetrySubscription;
  List<Map<String, String>> _paired = [];
  ScannerTelemetry? _state;
  int _tab = 0, _selectedCell = 0;
  int _cellProfileChoice = -1;
  String? _selectedAddress, _activeSessionId;
  String _connectionLabel =
      'Pair the ESP32 in Android Bluetooth settings first';
  double _gain = 1;
  int _threshold = 60;
  bool _busy = false, _bars = false, _surface = false, _settingsSeen = false;

  bool get _connected => _client.isConnected;
  Color get _profileColor {
    final parsed = int.tryParse(
      (_state?.profileColor ?? '').replaceFirst('#', ''),
      radix: 16,
    );
    return parsed == null ? _teal : Color(0xFF000000 | parsed);
  }

  Color _colorForHex(String hex, {Color fallback = _teal}) {
    final parsed = int.tryParse(hex.replaceFirst('#', ''), radix: 16);
    if (parsed == null) return fallback;
    return Color(parsed > 0xFFFFFF ? parsed : 0xFF000000 | parsed);
  }

  String _hexForColor(Color color) =>
      '#${color.toARGB32().toRadixString(16).substring(2).toUpperCase()}';

  SurveySession? get _activeSession {
    for (final session in _sessions) {
      if (session.id == _activeSessionId) return session;
    }
    return null;
  }

  @override
  void initState() {
    super.initState();
    _telemetrySubscription = _client.telemetry.listen(
      _onTelemetry,
      onError: (Object e) {
        if (mounted) setState(() => _connectionLabel = 'SPP read error: $e');
      },
    );
    _restoreSessions();
  }

  Future<void> _restoreSessions() async {
    final loaded = await _repository.load();
    if (!mounted) return;
    setState(() => _sessions.addAll(loaded));
  }

  void _onTelemetry(ScannerTelemetry next) {
    if (!mounted) return;
    final signal = next.signalPct ?? next.anomalyPct;
    setState(() {
      _state = next;
      if (!_settingsSeen) {
        _gain = next.digitalGain.clamp(.25, 8);
        _threshold = next.thresholdMv.clamp(1, 3000);
        _settingsSeen = true;
      }
      if (signal != null) {
        _signalHistory.add(signal.toDouble().clamp(0, 100));
        if (_signalHistory.length > 100) _signalHistory.removeAt(0);
      }
      _connectionLabel = 'Connected · ${next.firmwareVersion}';
    });
  }

  Future<void> _loadPairedDevices() async {
    setState(() {
      _busy = true;
      _connectionLabel = 'Requesting Android Bluetooth permission…';
    });
    try {
      final devices = await _client.pairedDevices();
      if (!mounted) return;
      setState(() {
        _paired = devices;
        _connectionLabel = devices.isEmpty
            ? 'Pair FieldAtlas-v8 in Android Bluetooth settings, then reload'
            : 'Select the paired ESP32 scanner';
        _selectedAddress = null;
      });
    } catch (error) {
      if (mounted) setState(() => _connectionLabel = error.toString());
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _connect(String address) async {
    final matches = _paired.where((d) => d['address'] == address);
    final device = matches.isEmpty ? <String, String>{} : matches.first;
    setState(() {
      _busy = true;
      _connectionLabel = 'Connecting over Bluetooth SPP…';
    });
    try {
      final ok = await _client.connect(address);
      if (!ok) {
        throw StateError(
          'Could not connect. Confirm the scanner is powered and paired.',
        );
      }
      if (!mounted) return;
      setState(() {
        _selectedAddress = address;
        _connectionLabel = 'Connected · ${device['name'] ?? address}';
      });
      await _client.ping();
    } catch (error) {
      if (mounted) {
        setState(() {
          _selectedAddress = null;
          _connectionLabel = error.toString();
        });
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _disconnect() async {
    if (_state?.scanMode == 'MANUAL_MAG' && _state?.manualScanActive == true) {
      try {
        await _client.stopManualScan();
      } catch (_) {
        // Disconnect still proceeds; manual mode never energizes the TX stage.
      }
    }
    await _client.disconnect();
    if (mounted) {
      setState(() {
        _connectionLabel = 'Disconnected';
        _selectedAddress = null;
      });
    }
  }

  Future<void> _startSession() async {
    final state = _state;
    if (!_connected || state == null) {
      _snack('Connect to the ESP32 and wait for telemetry before starting.');
      return;
    }
    if (state.scanMode == 'STANDARD') {
      if (!state.txEnabled) {
        _snack('STANDARD survey requires TX enabled on the scanner.');
        return;
      }
      if (!state.receiverBaselineValid ||
          !state.rxReadingValid ||
          state.rxExcessMv == null) {
        _snack(
          'STANDARD survey requires a valid RX baseline and live ADC sample. Ground-balance with TX on first.',
        );
        return;
      }
    } else if (state.scanMode == 'MANUAL_MAG') {
      if (state.magSensor.toLowerCase() == 'none' || !state.magBaselineValid) {
        _snack(
          'A detected RM3100/MMC5983MA and a valid magnetic baseline are required.',
        );
        return;
      }
    } else {
      _snack('This firmware supports STANDARD and MANUAL MAG only.');
      return;
    }

    final controller = TextEditingController(
      text: 'Survey ${DateTime.now().toLocal().toString().substring(0, 16)}',
    );
    final name = await showDialog<String>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(
          'Start ${state.scanMode == 'STANDARD' ? 'standard TX/RX' : 'manual magnetometer'} survey',
        ),
        content: TextField(
          controller: controller,
          maxLength: 48,
          decoration: const InputDecoration(labelText: 'Session name'),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context),
            child: const Text('CANCEL'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(context, controller.text.trim()),
            child: const Text('START'),
          ),
        ],
      ),
    );
    controller.dispose();
    if (name == null || name.isEmpty) return;
    final latestState = _state;
    if (latestState == null || latestState.scanMode != state.scanMode) {
      _snack(
        'Scanner mode changed while the session dialog was open. Try again.',
      );
      return;
    }
    if (latestState.scanMode == 'STANDARD' &&
        (!latestState.txEnabled ||
            !latestState.receiverBaselineValid ||
            !latestState.rxReadingValid ||
            latestState.rxExcessMv == null)) {
      _snack(
        'STANDARD readiness changed. TX, RX baseline, and a fresh ADC sample are required.',
      );
      return;
    }
    if (latestState.scanMode == 'MANUAL_MAG' &&
        (latestState.magSensor.toLowerCase() == 'none' ||
            !latestState.magBaselineValid)) {
      _snack(
        'Magnetometer readiness changed. Re-check the sensor and baseline.',
      );
      return;
    }
    if (state.scanMode == 'MANUAL_MAG') {
      try {
        await _client.startManualScan();
      } catch (error) {
        _snack('$error');
        return;
      }
    }
    final session = SurveySession(
      id: DateTime.now().microsecondsSinceEpoch.toString(),
      name: name,
      startedAt: DateTime.now(),
      scanMode: state.scanMode,
    );
    setState(() {
      _sessions.insert(0, session);
      _activeSessionId = session.id;
      _cellProfileChoice = -1;
      _grid.fillRange(0, 64, 0);
      _occupied.fillRange(0, 64, false);
      _cellColors.fillRange(0, 64, null);
      _selectedCell = 0;
    });
    await _persistSessions();
  }

  Future<void> _stopSession() async {
    if (_connected && _activeSession?.scanMode == 'MANUAL_MAG') {
      try {
        await _client.stopManualScan();
      } catch (error) {
        _snack('$error');
      }
    }
    setState(() => _activeSessionId = null);
    await _persistSessions();
  }

  Future<void> _markSample() async {
    final state = _state;
    final session = _activeSession;
    if (state == null || session == null) {
      _snack('Start a survey session before marking a reading.');
      return;
    }
    if (state.scanMode != session.scanMode) {
      _snack(
        'The scanner mode changed. Set the session mode again before marking.',
      );
      return;
    }

    final isManual = session.scanMode == 'MANUAL_MAG';
    if (isManual) {
      if (!state.manualScanActive ||
          !state.magBaselineValid ||
          state.magDeltaG == null) {
        _snack(
          'Wait for an active MANUAL MAG scan with a valid magnetometer sample.',
        );
        return;
      }
    } else if (!state.txEnabled ||
        !state.receiverBaselineValid ||
        !state.rxReadingValid ||
        state.rxExcessMv == null) {
      _snack(
        'STANDARD capture needs TX on, a valid receiver baseline, and a fresh ADC reading.',
      );
      return;
    }

    final reading = state.signalPct ?? state.anomalyPct;
    if (reading == null) {
      _snack('No valid response percentage is available yet.');
      return;
    }
    final int? assignedProfileId;
    final String labelSource;
    if (_cellProfileChoice == -3) {
      assignedProfileId = null;
      labelSource = 'UNLABELED';
    } else if (_cellProfileChoice == -2) {
      final candidate = isManual ? null : state.classifiedProfileId;
      assignedProfileId = candidate != null &&
              candidate >= 0 &&
              candidate < _profiles.length
          ? candidate
          : null;
      labelSource = assignedProfileId == null
          ? 'LIVE_MATCH_NONE'
          : 'LIVE_CLASSIFIER';
    } else if (_cellProfileChoice >= 0) {
      assignedProfileId = _cellProfileChoice;
      labelSource = 'MANUAL_LABEL';
    } else if (isManual) {
      assignedProfileId = null;
      labelSource = 'MAGNETOMETER_ONLY';
    } else {
      assignedProfileId = state.profileId >= 0 &&
              state.profileId < _profiles.length
          ? state.profileId
          : null;
      labelSource = 'SCANNER_PROFILE';
    }
    final assignedProfile = assignedProfileId == null
        ? null
        : _profiles[assignedProfileId];
    final profile = assignedProfile?.name ??
        (isManual ? 'MAG-ONLY' : 'UNLABELED');
    final category = assignedProfile?.category ??
        (isManual ? 'MAGNETOMETER ONLY' : state.mode);
    final sampleColor = assignedProfile?.color ??
        (isManual ? const Color(0xFF2EC4B6) : _teal);
    final point = SurveyPoint(
      cell: _selectedCell + 1,
      value: reading,
      profile: profile,
      sensor: state.magSensor,
      scanMode: session.scanMode,
      category: category,
      colorHex: _hexForColor(sampleColor),
      profileId: assignedProfileId,
      labelSource: labelSource,
      targetHit: state.targetHit,
      rxAdcSource: isManual ? 'N/A' : state.rxAdcSource,
      rxEnvelopeMv: isManual ? null : state.rxEnvelopeMv,
      rxExcessMv: isManual ? null : state.rxExcessMv,
      similarityPct: labelSource == 'LIVE_CLASSIFIER'
          ? state.similarityPct
          : null,
      magDeltaG: state.magDeltaG,
      magXG: state.magXG,
      magYG: state.magYG,
      magZG: state.magZG,
      time: DateTime.now(),
    );
    final index = _sessions.indexWhere((s) => s.id == session.id);
    if (index < 0) return;
    final previous = _sessions[index];
    setState(() {
      final points = [
        ...previous.points.where((p) => p.cell != point.cell),
        point,
      ]..sort((a, b) => a.cell.compareTo(b.cell));
      _sessions[index] = SurveySession(
        id: previous.id,
        name: previous.name,
        startedAt: previous.startedAt,
        scanMode: previous.scanMode,
        points: points,
      );
      _grid[_selectedCell] = reading.toDouble();
      _occupied[_selectedCell] = true;
      _cellColors[_selectedCell] = sampleColor;
      final nextCell = _nextEmptyCell((_selectedCell + 1) % 64);
      if (nextCell != null) _selectedCell = nextCell;
    });
    await _persistSessions();
    HapticFeedback.selectionClick();
    unawaited(SystemSound.play(SystemSoundType.click));
    if (mounted) {
      _snack(
        _occupied.every((value) => value)
            ? 'Grid complete: all 64 cells have readings.'
            : 'Marked cell ${point.cell}; ready for cell ${_selectedCell + 1}.',
      );
    }
  }

  int? _nextEmptyCell(int start) {
    for (var offset = 0; offset < 64; offset++) {
      final cell = (start + offset) % 64;
      if (!_occupied[cell]) return cell;
    }
    return null;
  }

  Future<void> _selectSession(SurveySession? session) async {
    if (session == null) return;
    setState(() {
      _activeSessionId = session.id;
      _grid.fillRange(0, 64, 0);
      _occupied.fillRange(0, 64, false);
      _cellColors.fillRange(0, 64, null);
      for (final point in session.points) {
        if (point.cell >= 1 && point.cell <= 64) {
          final i = point.cell - 1;
          _grid[i] = point.value.toDouble();
          _occupied[i] = true;
          _cellColors[i] = _colorForHex(
            point.colorHex,
            fallback: session.scanMode == 'MANUAL_MAG'
                ? const Color(0xFF2EC4B6)
                : _teal,
          );
        }
      }
      _selectedCell = _nextEmptyCell(0) ?? 0;
    });
  }

  Future<void> _clearGrid() async {
    final session = _activeSession;
    if (session == null) {
      setState(() {
        _grid.fillRange(0, 64, 0);
        _occupied.fillRange(0, 64, false);
        _cellColors.fillRange(0, 64, null);
      });
      return;
    }
    final index = _sessions.indexWhere((s) => s.id == session.id);
    if (index >= 0) {
      setState(
        () => _sessions[index] = SurveySession(
          id: session.id,
          name: session.name,
          startedAt: session.startedAt,
          scanMode: session.scanMode,
        ),
      );
    }
    setState(() {
      _grid.fillRange(0, 64, 0);
      _occupied.fillRange(0, 64, false);
      _cellColors.fillRange(0, 64, null);
      _selectedCell = 0;
    });
    await _persistSessions();
  }

  Future<void> _exportSession(SurveySession session) async {
    final csv = _repository.toCsv(session);
    final file = File(
      '${Directory.systemTemp.path}/field-atlas-${session.id}.csv',
    );
    await file.writeAsBytes(utf8.encode(csv), flush: true);
    await SharePlus.instance.share(
      ShareParams(
        files: [XFile(file.path, mimeType: 'text/csv')],
        subject: session.name,
        title: 'Export survey CSV',
      ),
    );
  }

  Future<void> _deleteSession(SurveySession session) async {
    setState(() {
      _sessions.removeWhere((s) => s.id == session.id);
      if (_activeSessionId == session.id) _activeSessionId = null;
    });
    await _persistSessions();
  }

  Future<void> _persistSessions() => _repository.save(_sessions);

  Future<void> _setAcquisitionMode(String mode) async {
    if (!_connected) {
      _snack('Connect to the ESP32 before changing scan mode.');
      return;
    }
    if (mode != 'STANDARD' && mode != 'MANUAL_MAG') {
      _snack('Only STANDARD and MANUAL MAG are supported.');
      return;
    }
    try {
      await _client.setScanMode(mode);
    } catch (error) {
      _snack('$error');
    }
  }

  Future<void> _sendGain(double value) async {
    setState(() => _gain = value);
    try {
      await _client.setGain(value);
    } catch (error) {
      _snack('$error');
    }
  }

  Future<void> _sendThreshold(double value) async {
    setState(() => _threshold = value.round());
    try {
      await _client.setThreshold(value.round());
    } catch (error) {
      _snack('$error');
    }
  }

  void _selectCell(TapDownDetails details) {
    final render = _gridKey.currentContext?.findRenderObject();
    if (render is! RenderBox) return;
    final local = render.globalToLocal(details.globalPosition);
    final size = render.size;
    final col = (local.dx / size.width * 8).floor().clamp(0, 7);
    final row = (local.dy / size.height * 8).floor().clamp(0, 7);
    setState(() => _selectedCell = row * 8 + col);
  }

  void _handleSurfaceScaleStart(ScaleStartDetails details) {
    _surfaceZoomStart = _surfaceZoom;
    _surfaceLastTwist = 0;
  }

  void _handleSurfaceScaleUpdate(ScaleUpdateDetails details) {
    setState(() {
      _surfaceRotationY +=
          details.focalPointDelta.dx * .009 +
          (details.rotation - _surfaceLastTwist);
      _surfaceRotationX =
          (_surfaceRotationX + details.focalPointDelta.dy * .009)
              .clamp(-1.45, 1.45);
      _surfaceZoom = (_surfaceZoomStart * details.scale).clamp(.55, 1.8);
      _surfaceLastTwist = details.rotation;
    });
  }

  void _snack(String message) => ScaffoldMessenger.of(
    context,
  ).showSnackBar(SnackBar(content: Text(message)));

  @override
  void dispose() {
    _telemetrySubscription?.cancel();
    unawaited(_client.dispose());
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final pages = [
      _scanPage(),
      _surveyPage(),
      _sessionsPage(),
      _profilesPage(),
    ];
    return Scaffold(
      appBar: AppBar(
        title: const Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              'FIELD ATLAS',
              style: TextStyle(
                fontSize: 16,
                letterSpacing: 1.6,
                fontWeight: FontWeight.bold,
              ),
            ),
            Text(
              'ANDROID COMPANION · v8.1.0',
              style: TextStyle(
                fontSize: 9,
                color: Colors.white54,
                letterSpacing: 1,
              ),
            ),
          ],
        ),
        actions: [
          IconButton(
            tooltip: _connected ? 'Disconnect' : 'Load paired devices',
            onPressed: _busy
                ? null
                : (_connected ? _disconnect : _loadPairedDevices),
            icon: Icon(
              _connected
                  ? Icons.bluetooth_connected
                  : Icons.bluetooth_searching,
            ),
          ),
        ],
      ),
      body: SafeArea(child: pages[_tab]),
      bottomNavigationBar: NavigationBar(
        selectedIndex: _tab,
        onDestinationSelected: (v) => setState(() => _tab = v),
        destinations: const [
          NavigationDestination(icon: Icon(Icons.radar), label: 'SCAN'),
          NavigationDestination(icon: Icon(Icons.grid_on), label: 'SURVEY'),
          NavigationDestination(
            icon: Icon(Icons.folder_open),
            label: 'SESSIONS',
          ),
          NavigationDestination(
            icon: Icon(Icons.palette_outlined),
            label: 'PROFILES',
          ),
        ],
      ),
    );
  }

  Widget _scanPage() => ListView(
    padding: const EdgeInsets.all(16),
    children: [
      _card(
        Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Icon(
                  Icons.circle,
                  size: 10,
                  color: _connected ? _teal : _copper,
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: Text(
                    _connectionLabel,
                    style: const TextStyle(fontWeight: FontWeight.w600),
                  ),
                ),
                if (_busy)
                  const SizedBox(
                    width: 18,
                    height: 18,
                    child: CircularProgressIndicator(strokeWidth: 2),
                  ),
              ],
            ),
            if (!_connected) ...[
              if (_paired.isEmpty)
                Align(
                  alignment: Alignment.centerLeft,
                  child: TextButton.icon(
                    onPressed: _busy ? null : _loadPairedDevices,
                    icon: const Icon(Icons.refresh),
                    label: const Text('Load paired ESP32 devices'),
                  ),
                )
              else
                DropdownButton<String>(
                  isExpanded: true,
                  hint: const Text('Select paired scanner'),
                  value: _selectedAddress,
                  items: _paired
                      .map(
                        (d) => DropdownMenuItem(
                          value: d['address'],
                          child: Text(
                            '${d['name'] ?? 'Bluetooth device'} · ${d['address'] ?? ''}',
                          ),
                        ),
                      )
                      .toList(),
                  onChanged: (address) {
                    if (address != null) _connect(address);
                  },
                ),
            ],
            Text(
              'Device ${_state?.deviceId ?? '—'} · FW ${_state?.firmwareVersion ?? '—'} · MAG ${_state?.magSensor ?? '—'}',
              style: const TextStyle(color: Colors.white60, fontSize: 11),
            ),
            Text(
              'RX ${_state?.rxAdcSource ?? '—'} · ADS ${_state?.ads1256Available == true ? 'ready' : 'not detected'} · baseline ${_state?.receiverBaselineValid == true ? 'valid' : 'needed'}',
              style: const TextStyle(color: Colors.white54, fontSize: 10),
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),
      _card(
        Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                const Expanded(
                  child: Text(
                    'LIVE RESPONSE',
                    style: TextStyle(
                      letterSpacing: 1.3,
                      fontWeight: FontWeight.bold,
                    ),
                  ),
                ),
                SegmentedButton<bool>(
                  segments: const [
                    ButtonSegment(value: false, label: Text('WAVE')),
                    ButtonSegment(value: true, label: Text('BARS')),
                  ],
                  selected: {_bars},
                  onSelectionChanged: (s) => setState(() => _bars = s.first),
                ),
              ],
            ),
            SizedBox(
              height: 150,
              child: CustomPaint(
                painter: SignalPainter(
                  List<double>.of(_signalHistory),
                  bars: _bars,
                  color: _profileColor,
                ),
                child: const SizedBox.expand(),
              ),
            ),
            Wrap(
              alignment: WrapAlignment.spaceBetween,
              spacing: 14,
              runSpacing: 8,
              children: [
                Text(
                  'Signal ${_state?.signalPct == null ? '—' : '${_state!.signalPct}%'}',
                ),
                Text(
                  'Anomaly ${_state?.anomalyPct == null ? '—' : '${_state!.anomalyPct}%'}',
                ),
                Text(
                  _state?.scanMode == 'MANUAL_MAG'
                      ? (_state?.targetHit == true
                            ? 'MAGNETIC ANOMALY'
                            : 'MANUAL MAG SCAN')
                      : (_state?.targetHit == true
                            ? 'TARGET RESPONSE'
                            : 'SCANNING'),
                  style: TextStyle(
                    color: _state?.targetHit == true
                        ? _profileColor
                        : Colors.white60,
                  ),
                ),
              ],
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),
      _card(
        Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text(
              'SCANNER CONTROLS',
              style: TextStyle(letterSpacing: 1.2, fontWeight: FontWeight.bold),
            ),
            Row(
              children: [
                const SizedBox(width: 56, child: Text('Gain')),
                Expanded(
                  child: Slider(
                    value: _gain.clamp(.25, 8),
                    min: .25,
                    max: 8,
                    divisions: 31,
                    label: '${_gain.toStringAsFixed(2)}×',
                    onChanged: (v) => setState(() => _gain = v),
                    onChangeEnd: _sendGain,
                  ),
                ),
                Text('${_gain.toStringAsFixed(2)}×'),
              ],
            ),
            Row(
              children: [
                const SizedBox(width: 56, child: Text('RX mV')),
                Expanded(
                  child: Slider(
                    value: _threshold.toDouble().clamp(1, 3000),
                    min: 1,
                    max: 3000,
                    divisions: 2999,
                    label: '$_threshold',
                    onChanged: (v) => setState(() => _threshold = v.round()),
                    onChangeEnd: _sendThreshold,
                  ),
                ),
                Text('$_threshold'),
              ],
            ),
            const Text(
              'Digital response scaling is separate from analog MCP600 gain. Threshold is bounded by firmware.',
              style: TextStyle(color: Colors.white54, fontSize: 11),
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),
      _card(
        Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text(
              'CURRENT PROFILE RESPONSE',
              style: TextStyle(letterSpacing: 1.1, fontWeight: FontWeight.bold),
            ),
            const SizedBox(height: 8),
            Row(
              children: [
                Container(
                  width: 14,
                  height: 14,
                  decoration: BoxDecoration(
                    color: _profileColor,
                    shape: BoxShape.circle,
                  ),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: Text(
                    _state?.scanMode == 'MANUAL_MAG'
                        ? 'MAG-ONLY · ${_state?.mode ?? '—'}'
                        : '${_state?.profileName ?? '—'} · ${_state?.mode ?? '—'}',
                  ),
                ),
                Text(
                  _state?.scanMode == 'MANUAL_MAG'
                      ? 'not classified'
                      : '${_state?.similarityPct == null ? '—' : '${_state!.similarityPct}%'} match',
                ),
              ],
            ),
            const SizedBox(height: 4),
            Text(
              'Experimental signature match · not verified metal identification',
              style: TextStyle(color: _copper.withOpacity(.9), fontSize: 11),
            ),
          ],
        ),
      ),
      const SizedBox(height: 12),
      _card(
        Wrap(
          spacing: 18,
          runSpacing: 8,
          children: [
            Text('RX ${_state?.rxEnvelopeMv.toStringAsFixed(1) ?? '—'} mV'),
            Text('ΔRX ${_state?.rxExcessMv?.toStringAsFixed(1) ?? '—'} mV'),
            Text('ΔB ${_state?.magDeltaG?.toStringAsFixed(5) ?? '—'} G'),
            Text(
              'TX ${_state?.txEnabled == true ? 'ON' : 'OFF'} · ${_state?.frequencyHz ?? 0} Hz',
            ),
          ],
        ),
      ),
      const Padding(
        padding: EdgeInsets.only(top: 12),
        child: Text(
          'Response values are measurements from one selected sensor source. The app does not infer target shape, depth, distance, or probability.',
          style: TextStyle(color: Colors.white54, fontSize: 11),
        ),
      ),
    ],
  );

  Widget _acquisitionModeCard({bool sessionActive = false}) {
    const modes = ['STANDARD', 'MANUAL_MAG'];
    final selected = modes.contains(_state?.scanMode)
        ? _state!.scanMode
        : 'STANDARD';
    return _card(
      Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text(
            'ACQUISITION MODE',
            style: TextStyle(letterSpacing: 1.2, fontWeight: FontWeight.bold),
          ),
          const SizedBox(height: 8),
          SegmentedButton<String>(
            segments: const [
              ButtonSegment(value: 'STANDARD', label: Text('STANDARD')),
              ButtonSegment(value: 'MANUAL_MAG', label: Text('MANUAL MAG')),
            ],
            selected: {selected},
            onSelectionChanged: _connected && !sessionActive
                ? (values) => _setAcquisitionMode(values.first)
                : null,
          ),
          const SizedBox(height: 8),
          const Text(
            'STANDARD uses TX plus conditioned MCP6002 receiver output through ADS1256 when detected (GPIO34 is fallback), with RM3100/MMC5983MA anomaly context. MANUAL MAG uses the available magnetometer only and forces TX off. Choose the mode before starting a survey.',
            style: TextStyle(color: Colors.white54, fontSize: 11),
          ),
        ],
      ),
    );
  }

  Widget _surveyPage() {
    final session = _activeSession;
    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        _acquisitionModeCard(sessionActive: session != null),
        const SizedBox(height: 12),
        _card(
          Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  const Expanded(
                    child: Text(
                      'CELL SURVEY',
                      style: TextStyle(
                        letterSpacing: 1.3,
                        fontWeight: FontWeight.bold,
                      ),
                    ),
                  ),
                  SegmentedButton<bool>(
                    segments: const [
                      ButtonSegment(value: false, label: Text('2D')),
                      ButtonSegment(value: true, label: Text('3D')),
                    ],
                    selected: {_surface},
                    onSelectionChanged: (s) =>
                        setState(() => _surface = s.first),
                  ),
                ],
              ),
              const SizedBox(height: 5),
              Text(
                session == null
                    ? (_state?.scanMode == 'STANDARD'
                          ? 'Standard TX/RX grid capture · choose STANDARD before starting'
                          : 'Magnetometer-only grid capture · choose MANUAL MAG before starting')
                    : '${session.name} · ${session.scanMode}',
                style: const TextStyle(color: Colors.white60, fontSize: 12),
              ),
              const SizedBox(height: 10),
              DropdownButton<int>(
                isExpanded: true,
                value: _cellProfileChoice,
                hint: const Text('Select cell label'),
                items: [
                  DropdownMenuItem(
                    value: -1,
                    child: Text(
                      _state?.scanMode == 'MANUAL_MAG'
                          ? 'Magnetometer-only · no metal profile'
                          : 'Current STANDARD profile · ${_state?.profileName ?? 'unavailable'}',
                    ),
                  ),
                  const DropdownMenuItem(
                    value: -2,
                    child: Text('Live classifier match (if available)'),
                  ),
                  const DropdownMenuItem(
                    value: -3,
                    child: Text('No profile label'),
                  ),
                  for (var i = 0; i < _profiles.length; i++)
                    DropdownMenuItem(
                      value: i,
                      child: Text('Manually label · ${_profiles[i].name}'),
                    ),
                ],
                onChanged: session == null
                    ? null
                    : (value) {
                        if (value != null) setState(() => _cellProfileChoice = value);
                      },
              ),
              const Text(
                'Selection applies to marked cells until changed. Manual labels are annotations, not verified metal identification.',
                style: TextStyle(color: Colors.white54, fontSize: 10),
              ),
              const SizedBox(height: 8),
              SizedBox(
                height: 300,
                child: GestureDetector(
                  key: _gridKey,
                  onTapDown: _surface ? null : _selectCell,
                  onScaleStart: _surface ? _handleSurfaceScaleStart : null,
                  onScaleUpdate: _surface ? _handleSurfaceScaleUpdate : null,
                  child: CustomPaint(
                    painter: SurveyPainter(
                      List<double>.of(_grid),
                      List<bool>.of(_occupied),
                      List<Color?>.of(_cellColors),
                      _selectedCell,
                      surface: _surface,
                      rotationX: _surfaceRotationX,
                      rotationY: _surfaceRotationY,
                      zoom: _surfaceZoom,
                    ),
                    child: const SizedBox.expand(),
                  ),
                ),
              ),
              const SizedBox(height: 8),
              Text(
                'Cell ${_selectedCell + 1} · ${_occupied[_selectedCell] ? '${_grid[_selectedCell].toStringAsFixed(0)}% response' : 'empty'} · ${_occupied.where((v) => v).length}/64 marked',
                style: const TextStyle(color: Colors.white70),
              ),
              const SizedBox(height: 10),
              Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  FilledButton.icon(
                    onPressed: session == null
                        ? _startSession
                        : (_state == null ? null : _markSample),
                    icon: Icon(
                      session == null
                          ? Icons.play_arrow
                          : Icons.check_circle_outline,
                    ),
                    label: Text(
                      session == null
                          ? 'START SESSION'
                          : (_occupied[_selectedCell]
                                ? 'UPDATE CELL'
                                : 'MARK & NEXT'),
                    ),
                  ),
                  if (session != null)
                    OutlinedButton.icon(
                      onPressed: _stopSession,
                      icon: const Icon(Icons.stop),
                      label: const Text('STOP'),
                    ),
                  if (session == null && _state?.scanMode == 'MANUAL_MAG')
                    OutlinedButton.icon(
                      onPressed: () => _setAcquisitionMode('STANDARD'),
                      icon: const Icon(Icons.radar),
                      label: const Text('RETURN TO STANDARD'),
                    ),
                  OutlinedButton.icon(
                    onPressed: _clearGrid,
                    icon: const Icon(Icons.delete_outline),
                    label: const Text('CLEAR GRID'),
                  ),
                  if (session != null)
                    OutlinedButton.icon(
                      onPressed: () => _exportSession(session),
                      icon: const Icon(Icons.ios_share),
                      label: const Text('EXPORT CSV'),
                    ),
                ],
              ),
            ],
          ),
        ),
        const SizedBox(height: 12),
        _card(
          Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              const Text(
                'LIVE SAMPLE',
                style: TextStyle(
                  letterSpacing: 1.2,
                  fontWeight: FontWeight.bold,
                ),
              ),
              const SizedBox(height: 6),
              Text(
                _state?.scanMode == 'MANUAL_MAG'
                    ? 'Mag response ${_state?.signalPct == null ? '—' : '${_state!.signalPct}%'} · ΔB ${_state?.magDeltaG?.toStringAsFixed(5) ?? '—'} G · ${_state?.magSensor ?? 'sensor unavailable'}'
                    : 'TX/RX response ${_state?.signalPct == null ? '—' : '${_state!.signalPct}%'} · RX ${_state?.rxEnvelopeMv.toStringAsFixed(1) ?? '—'} mV · ΔRX ${_state?.rxExcessMv?.toStringAsFixed(1) ?? '—'} mV · ${_state?.rxAdcSource ?? 'ADC'}',
              ),
              const SizedBox(height: 6),
              Text(
                _state?.scanMode == 'MANUAL_MAG'
                    ? 'Manual scan ${_state?.manualScanActive == true ? 'ACTIVE' : 'STOPPED'} · MAG baseline ${_state?.magBaselineValid == true ? 'valid' : 'required'}'
                    : 'TX ${_state?.txEnabled == true ? 'ON' : 'OFF'} · RX baseline ${_state?.receiverBaselineValid == true ? 'valid' : 'required'} · sample ${_state?.rxReadingValid == true ? 'valid' : 'waiting'}',
                style: const TextStyle(color: Colors.white70, fontSize: 11),
              ),
              const SizedBox(height: 6),
              const Text(
                'Place the sensor over each cell, then press MARK & NEXT; the app advances to the next empty cell. STANDARD records RX/ADC and profile-match context; MANUAL MAG records magnetic response only. Neither is verified material identification, and no GPS/position encoder is present.',
                style: TextStyle(color: Colors.white54, fontSize: 11),
              ),
            ],
          ),
        ),
        const Padding(
          padding: EdgeInsets.only(top: 12),
          child: Text(
            'Drag the 3D-style surface to rotate it; height and color represent only relative measured response in each captured cell. This is not a volumetric/object-shape, size, depth, distance, or metal-identity estimate. The experimental classifier is not a validated metal detector.',
            style: TextStyle(color: Colors.white54, fontSize: 11),
          ),
        ),
      ],
    );
  }

  Widget _sessionsPage() {
    if (_sessions.isEmpty) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(28),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Icon(Icons.folder_open, size: 42, color: _teal),
              const SizedBox(height: 12),
              const Text('No saved survey sessions'),
              const SizedBox(height: 12),
              FilledButton.icon(
                onPressed: _startSession,
                icon: const Icon(Icons.add),
                label: const Text('START A SURVEY'),
              ),
            ],
          ),
        ),
      );
    }
    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        Row(
          children: [
            const Expanded(
              child: Text(
                'SAVED ON THIS PHONE',
                style: TextStyle(
                  letterSpacing: 1.2,
                  fontWeight: FontWeight.bold,
                ),
              ),
            ),
            TextButton.icon(
              onPressed: _startSession,
              icon: const Icon(Icons.add),
              label: const Text('NEW'),
            ),
          ],
        ),
        const Text(
          'Sessions are stored locally in app preferences and are not uploaded.',
          style: TextStyle(color: Colors.white54, fontSize: 11),
        ),
        const SizedBox(height: 10),
        for (final session in _sessions)
          _card(
            ListTile(
              contentPadding: EdgeInsets.zero,
              title: Text(session.name),
              subtitle: Text(
                '${session.points.length}/64 cells · ${session.scanMode} · ${session.startedAt.toLocal()}',
              ),
              onTap: () {
                setState(() => _tab = 1);
                _selectSession(session);
              },
              trailing: PopupMenuButton<String>(
                onSelected: (value) {
                  if (value == 'export') _exportSession(session);
                  if (value == 'delete') _deleteSession(session);
                },
                itemBuilder: (_) => const [
                  PopupMenuItem(value: 'export', child: Text('Export CSV')),
                  PopupMenuItem(value: 'delete', child: Text('Delete session')),
                ],
                child: const Icon(Icons.more_vert),
              ),
            ),
          ),
      ],
    );
  }

  Widget _profilesPage() => ListView(
    padding: const EdgeInsets.all(16),
    children: [
      _card(
        Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text(
              'REGISTERED PROFILE PALETTE',
              style: TextStyle(letterSpacing: 1.2, fontWeight: FontWeight.bold),
            ),
            const SizedBox(height: 6),
            const Text(
              'The current firmware selects one profile at a time. Colors identify the configured profile or experimental match; they do not confirm material identity.',
              style: TextStyle(color: Colors.white54, fontSize: 11),
            ),
            const SizedBox(height: 12),
            for (final group in [
              'NON-FERROUS',
              'FERROUS',
              'GROUND',
              'VOID TEST',
            ]) ...[
              Padding(
                padding: const EdgeInsets.symmetric(vertical: 7),
                child: Text(
                  group,
                  style: const TextStyle(
                    color: _teal,
                    fontSize: 11,
                    letterSpacing: 1.4,
                    fontWeight: FontWeight.bold,
                  ),
                ),
              ),
              for (var i = 0; i < _profiles.length; i++)
                if (_profiles[i].category == group) _profileRow(i),
            ],
          ],
        ),
      ),
    ],
  );

  Widget _profileRow(int index) {
    final profile = _profiles[index];
    final active =
        _state?.profileName.toLowerCase() == profile.name.toLowerCase();
    return Container(
      margin: const EdgeInsets.only(bottom: 6),
      padding: const EdgeInsets.all(10),
      decoration: BoxDecoration(
        color: active
            ? profile.color.withOpacity(.16)
            : Colors.white.withOpacity(.025),
        borderRadius: BorderRadius.circular(9),
        border: Border.all(
          color: active ? profile.color.withOpacity(.6) : Colors.white10,
        ),
      ),
      child: Row(
        children: [
          Container(
            width: 13,
            height: 13,
            decoration: BoxDecoration(
              color: profile.color,
              shape: BoxShape.circle,
            ),
          ),
          const SizedBox(width: 10),
          Expanded(child: Text(profile.name)),
          if (active)
            const Text(
              'ACTIVE',
              style: TextStyle(color: _teal, fontSize: 10, letterSpacing: 1),
            ),
          if (_state?.classifiedProfileId == index)
            const Text(
              'MATCH',
              style: TextStyle(color: _copper, fontSize: 10, letterSpacing: 1),
            ),
        ],
      ),
    );
  }

  Widget _card(Widget child) => Container(
    padding: const EdgeInsets.all(14),
    decoration: BoxDecoration(
      color: _panel,
      borderRadius: BorderRadius.circular(16),
      border: Border.all(color: Colors.white10),
    ),
    child: child,
  );
}
