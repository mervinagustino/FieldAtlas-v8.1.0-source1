import 'dart:convert';

class ScannerTelemetry {
  const ScannerTelemetry({
    required this.sequence,
    required this.deviceId,
    required this.firmwareVersion,
    required this.magSensor,
    required this.signalPct,
    required this.anomalyPct,
    required this.targetHit,
    required this.mode,
    required this.profileId,
    required this.profileName,
    required this.profileColor,
    required this.rxEnvelopeMv,
    required this.rxExcessMv,
    required this.magXG,
    required this.magYG,
    required this.magZG,
    required this.magDeltaG,
    required this.frequencyHz,
    required this.txEnabled,
    required this.dutyPct,
    required this.digitalGain,
    required this.thresholdMv,
    required this.classifiedProfileId,
    required this.similarityPct,
    required this.scanMode,
    required this.manualScanActive,
    required this.magBaselineValid,
    required this.rxAdcSource,
    required this.ads1256Available,
    required this.rxReadingValid,
    required this.receiverBaselineValid,
  });

  final int sequence;
  final String deviceId,
      firmwareVersion,
      magSensor,
      mode,
      profileName,
      profileColor,
      scanMode,
      rxAdcSource;
  final int profileId, frequencyHz, dutyPct, thresholdMv;
  final int? signalPct, anomalyPct, classifiedProfileId, similarityPct;
  final bool targetHit,
      txEnabled,
      manualScanActive,
      magBaselineValid,
      ads1256Available,
      rxReadingValid,
      receiverBaselineValid;
  final double rxEnvelopeMv, digitalGain;
  final double? rxExcessMv, magXG, magYG, magZG, magDeltaG;

  static ScannerTelemetry? tryParse(String line) {
    try {
      final raw = Map<String, dynamic>.from(jsonDecode(line) as Map);
      if (raw['protocolVersion'] != 1) return null;
      return ScannerTelemetry(
        sequence: _integer(raw['seq']) ?? 0,
        deviceId: _text(raw['deviceId'], 'ESP32'),
        firmwareVersion: _text(raw['firmwareVersion'], 'unknown'),
        magSensor: _text(raw['magSensor'], 'NONE'),
        signalPct: _integer(raw['signalPct']),
        anomalyPct: _integer(raw['anomalyPct']),
        targetHit: raw['targetHit'] == true,
        mode: _text(raw['mode'], '—'),
        profileId: _integer(raw['profileId']) ?? 0,
        profileName: _text(raw['profileName'], '—'),
        profileColor: _text(raw['profileColor'], '#42D6C3'),
        rxEnvelopeMv: _number(raw['rxEnvelopeMv']) ?? 0,
        rxExcessMv: _number(raw['rxExcessMv']),
        magXG: _number(raw['magXG']),
        magYG: _number(raw['magYG']),
        magZG: _number(raw['magZG']),
        magDeltaG: _number(raw['magDeltaG']),
        frequencyHz: _integer(raw['frequency']) ?? 0,
        txEnabled: raw['txEnabled'] == true,
        dutyPct: _integer(raw['dutyPct']) ?? 0,
        digitalGain: _number(raw['digitalGain']) ?? 1,
        thresholdMv: _integer(raw['rxThresholdMv']) ?? 60,
        classifiedProfileId: _integer(raw['classifiedProfileId']),
        similarityPct: _integer(raw['similarityPct']),
        scanMode: _text(raw['scanMode'], 'STANDARD'),
        manualScanActive: raw['manualScanActive'] == true,
        magBaselineValid: raw['magBaselineValid'] == true,
        rxAdcSource: _text(raw['rxAdcSource'], 'UNKNOWN'),
        ads1256Available: raw['ads1256Available'] == true,
        rxReadingValid: raw['rxReadingValid'] == true,
        receiverBaselineValid: raw['receiverBaselineValid'] == true,
      );
    } catch (_) {
      return null;
    }
  }

  Map<String, Object?> toJson() => {
    'sequence': sequence,
    'deviceId': deviceId,
    'firmwareVersion': firmwareVersion,
    'magSensor': magSensor,
    'signalPct': signalPct,
    'anomalyPct': anomalyPct,
    'targetHit': targetHit,
    'mode': mode,
    'profileId': profileId,
    'profileName': profileName,
    'profileColor': profileColor,
    'rxEnvelopeMv': rxEnvelopeMv,
    'rxExcessMv': rxExcessMv,
    'magXG': magXG,
    'magYG': magYG,
    'magZG': magZG,
    'magDeltaG': magDeltaG,
    'frequencyHz': frequencyHz,
    'txEnabled': txEnabled,
    'dutyPct': dutyPct,
    'digitalGain': digitalGain,
    'thresholdMv': thresholdMv,
    'classifiedProfileId': classifiedProfileId,
    'similarityPct': similarityPct,
    'scanMode': scanMode,
    'manualScanActive': manualScanActive,
    'magBaselineValid': magBaselineValid,
    'rxAdcSource': rxAdcSource,
    'ads1256Available': ads1256Available,
    'rxReadingValid': rxReadingValid,
    'receiverBaselineValid': receiverBaselineValid,
  };
}

int? _integer(dynamic value) =>
    value is num ? value.toInt() : int.tryParse('$value');

double? _number(dynamic value) =>
    value is num ? value.toDouble() : double.tryParse('$value');

String _text(dynamic value, String fallback) =>
    value is String && value.isNotEmpty ? value : fallback;
