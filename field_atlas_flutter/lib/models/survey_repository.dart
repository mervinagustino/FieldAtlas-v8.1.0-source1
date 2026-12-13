import 'dart:convert';

import 'package:shared_preferences/shared_preferences.dart';

class SurveyPoint {
  const SurveyPoint({
    required this.cell,
    required this.value,
    required this.profile,
    required this.sensor,
    required this.time,
    this.scanMode = 'UNKNOWN',
    this.category = '',
    this.colorHex = '',
    this.rxAdcSource = 'UNKNOWN',
    this.profileId,
    this.labelSource = 'AUTO',
    this.targetHit = false,
    this.rxEnvelopeMv,
    this.rxExcessMv,
    this.similarityPct,
    this.magDeltaG,
    this.magXG,
    this.magYG,
    this.magZG,
  });

  final int cell, value;
  final int? profileId;
  final String profile, sensor, scanMode, category, colorHex, rxAdcSource;
  final String labelSource;
  final DateTime time;
  final bool targetHit;
  final int? similarityPct;
  final double? rxEnvelopeMv, rxExcessMv, magDeltaG, magXG, magYG, magZG;

  Map<String, Object?> toJson() => {
    'cell': cell,
    'value': value,
    'profile': profile,
    'sensor': sensor,
    'scanMode': scanMode,
    'category': category,
    'colorHex': colorHex,
    'rxAdcSource': rxAdcSource,
    'profileId': profileId,
    'labelSource': labelSource,
    'targetHit': targetHit,
    'rxEnvelopeMv': rxEnvelopeMv,
    'rxExcessMv': rxExcessMv,
    'similarityPct': similarityPct,
    'magDeltaG': magDeltaG,
    'magXG': magXG,
    'magYG': magYG,
    'magZG': magZG,
    'time': time.toIso8601String(),
  };

  factory SurveyPoint.fromJson(Map<String, dynamic> j) => SurveyPoint(
    cell: (j['cell'] as num).toInt(),
    value: (j['value'] as num).toInt(),
    profile: '${j['profile']}',
    sensor: '${j['sensor']}',
    scanMode: '${j['scanMode'] ?? 'UNKNOWN'}',
    category: '${j['category'] ?? ''}',
    colorHex: '${j['colorHex'] ?? ''}',
    rxAdcSource: '${j['rxAdcSource'] ?? 'UNKNOWN'}',
    profileId: _optionalInt(j['profileId']),
    labelSource: '${j['labelSource'] ?? 'AUTO'}',
    targetHit: j['targetHit'] == true,
    rxEnvelopeMv: _optionalDouble(j['rxEnvelopeMv']),
    rxExcessMv: _optionalDouble(j['rxExcessMv']),
    similarityPct: _optionalInt(j['similarityPct']),
    magDeltaG: _optionalDouble(j['magDeltaG']),
    magXG: _optionalDouble(j['magXG']),
    magYG: _optionalDouble(j['magYG']),
    magZG: _optionalDouble(j['magZG']),
    time:
        DateTime.tryParse('${j['time']}') ??
        DateTime.fromMillisecondsSinceEpoch(0),
  );
}

class SurveySession {
  SurveySession({
    required this.id,
    required this.name,
    required this.startedAt,
    this.scanMode = 'UNKNOWN',
    this.points = const [],
  });

  final String id, name, scanMode;
  final DateTime startedAt;
  final List<SurveyPoint> points;

  Map<String, Object?> toJson() => {
    'id': id,
    'name': name,
    'startedAt': startedAt.toIso8601String(),
    'scanMode': scanMode,
    'points': points.map((p) => p.toJson()).toList(),
  };

  factory SurveySession.fromJson(Map<String, dynamic> j) => SurveySession(
    id: '${j['id']}',
    name: '${j['name']}',
    startedAt:
        DateTime.tryParse('${j['startedAt']}') ??
        DateTime.fromMillisecondsSinceEpoch(0),
    scanMode: '${j['scanMode'] ?? 'UNKNOWN'}',
    points: (j['points'] as List? ?? [])
        .map((p) => SurveyPoint.fromJson(Map<String, dynamic>.from(p as Map)))
        .toList(),
  );
}

class SurveyRepository {
  static const _key = 'field_atlas_survey_sessions_v1';

  Future<List<SurveySession>> load() async {
    final prefs = await SharedPreferences.getInstance();
    final raw = prefs.getString(_key);
    if (raw == null) return [];
    try {
      return (jsonDecode(raw) as List)
          .map(
            (x) => SurveySession.fromJson(Map<String, dynamic>.from(x as Map)),
          )
          .toList();
    } catch (_) {
      return [];
    }
  }

  Future<void> save(List<SurveySession> sessions) async {
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString(
      _key,
      jsonEncode(sessions.map((s) => s.toJson()).toList()),
    );
  }

  String toCsv(SurveySession session) {
    final rows = <List<Object?>>[
      ['session', session.name],
      ['session_scan_mode', session.scanMode],
      ['started_at', session.startedAt.toIso8601String()],
      [
        'cell',
        'response_pct',
        'scan_mode',
        'category',
        'profile_or_result',
        'assigned_profile_id',
        'profile_label_source',
        'profile_color_hex',
        'target_hit',
        'rx_adc_source',
        'rx_envelope_mv',
        'rx_excess_mv',
        'classifier_similarity_pct',
        'mag_sensor',
        'mag_delta_g',
        'mag_x_g',
        'mag_y_g',
        'mag_z_g',
        'sampled_at',
      ],
      ...session.points.map(
        (p) => [
          p.cell,
          p.value,
          p.scanMode,
          p.category,
          p.profile,
          p.profileId,
          p.labelSource,
          p.colorHex,
          p.targetHit,
          p.rxAdcSource,
          p.rxEnvelopeMv,
          p.rxExcessMv,
          p.similarityPct,
          p.scanMode == 'MANUAL_MAG' ? p.sensor : '',
          p.magDeltaG,
          p.magXG,
          p.magYG,
          p.magZG,
          p.time.toIso8601String(),
        ],
      ),
    ];

    String esc(Object? value) {
      if (value == null) return '""';
      final s = '$value';
      return '"${s.replaceAll('"', '""')}"';
    }

    return rows.map((r) => r.map(esc).join(',')).join('\r\n');
  }
}

int? _optionalInt(dynamic value) =>
    value is num ? value.toInt() : int.tryParse('$value');

double? _optionalDouble(dynamic value) =>
    value is num ? value.toDouble() : double.tryParse('$value');
