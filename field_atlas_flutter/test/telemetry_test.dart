import 'package:field_atlas_companion/models/survey_repository.dart';
import 'package:field_atlas_companion/models/telemetry.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  group('ScannerTelemetry', () {
    test('parses ADS1256 standard TX/RX telemetry and health flags', () {
      const line =
          '{"protocolVersion":1,"seq":8,"deviceId":"AA01","firmwareVersion":"v8.1.0","magSensor":"RM3100-SPI","magXG":0.12,"magYG":-0.01,"magZG":0.88,"magDeltaG":0.04,"rxEnvelopeMv":723.0,"rxExcessMv":48.0,"signalPct":67,"anomalyPct":31,"targetHit":true,"mode":"NON-FERROUS","profileId":0,"profileName":"Gold","profileColor":"#FFD700","frequency":10000,"txEnabled":true,"dutyPct":10,"digitalGain":1.5,"rxThresholdMv":80,"classifiedProfileId":0,"similarityPct":84,"scanMode":"STANDARD","manualScanActive":false,"magBaselineValid":true,"receiverBaselineValid":true,"rxReadingValid":true,"rxAdcSource":"ADS1256","ads1256Available":true}';
      final state = ScannerTelemetry.tryParse(line);
      expect(state, isNotNull);
      expect(state!.magSensor, 'RM3100-SPI');
      expect(state.signalPct, 67);
      expect(state.profileName, 'Gold');
      expect(state.similarityPct, 84);
      expect(state.targetHit, isTrue);
      expect(state.scanMode, 'STANDARD');
      expect(state.txEnabled, isTrue);
      expect(state.rxAdcSource, 'ADS1256');
      expect(state.ads1256Available, isTrue);
      expect(state.rxReadingValid, isTrue);
      expect(state.receiverBaselineValid, isTrue);
    });

    test('supports manual magnetometer data and safe older-firmware defaults', () {
      final manual = ScannerTelemetry.tryParse(
        '{"protocolVersion":1,"magSensor":"MMC5983MA","magXG":0.1,"magDeltaG":0.02,"signalPct":44,"scanMode":"MANUAL_MAG","manualScanActive":true,"magBaselineValid":true,"receiverBaselineValid":false,"rxReadingValid":false,"rxAdcSource":"ADS1256","ads1256Available":true}',
      );
      expect(manual, isNotNull);
      expect(manual!.scanMode, 'MANUAL_MAG');
      expect(manual.magBaselineValid, isTrue);
      expect(manual.txEnabled, isFalse);

      final oldFirmware = ScannerTelemetry.tryParse(
        '{"protocolVersion":1,"magSensor":"NONE","magXG":null,"magDeltaG":null,"signalPct":null,"anomalyPct":null}',
      );
      expect(oldFirmware, isNotNull);
      expect(oldFirmware!.magXG, isNull);
      expect(oldFirmware.signalPct, isNull);
      expect(oldFirmware.scanMode, 'STANDARD');
      expect(oldFirmware.manualScanActive, isFalse);
      expect(oldFirmware.rxAdcSource, 'UNKNOWN');
      expect(oldFirmware.ads1256Available, isFalse);
      expect(oldFirmware.receiverBaselineValid, isFalse);
      expect(ScannerTelemetry.tryParse('{"protocolVersion":2}'), isNull);
      expect(ScannerTelemetry.tryParse('not json'), isNull);
    });
  });

  group('survey data', () {
    test('round-trips colored, classified standard cell metadata', () {
      final point = SurveyPoint(
        cell: 9,
        value: 67,
        profile: 'Gold',
        sensor: 'RM3100-SPI',
        scanMode: 'STANDARD',
        category: 'NON-FERROUS',
        colorHex: '#FFD700',
        profileId: 0,
        labelSource: 'MANUAL_LABEL',
        targetHit: true,
        rxAdcSource: 'ADS1256',
        rxEnvelopeMv: 723.0,
        rxExcessMv: 48.0,
        similarityPct: 84,
        magDeltaG: 0.02,
        magXG: 0.1,
        magYG: -0.2,
        magZG: 0.3,
        time: DateTime.utc(2026, 1, 1, 0, 1),
      );
      final decoded = SurveyPoint.fromJson(point.toJson());
      expect(decoded.scanMode, 'STANDARD');
      expect(decoded.profile, 'Gold');
      expect(decoded.colorHex, '#FFD700');
      expect(decoded.profileId, 0);
      expect(decoded.labelSource, 'MANUAL_LABEL');
      expect(decoded.rxAdcSource, 'ADS1256');
      expect(decoded.targetHit, isTrue);
      expect(decoded.similarityPct, 84);
    });

    test('exports quoted two-mode cell data and escapes embedded quotes', () {
      final session = SurveySession(
        id: 's1',
        name: 'Test "north"',
        startedAt: DateTime.utc(2026, 1, 1),
        scanMode: 'MANUAL_MAG',
        points: [
          SurveyPoint(
            cell: 9,
            value: 42,
            profile: 'MAG-ONLY',
            sensor: 'RM3100-SPI',
            scanMode: 'MANUAL_MAG',
            category: 'MAGNETOMETER ONLY',
            colorHex: '#2EC4B6',
            profileId: 1,
            labelSource: 'MANUAL_LABEL',
            rxAdcSource: 'N/A',
            magDeltaG: 0.02,
            magXG: 0.1,
            magYG: -0.2,
            magZG: 0.3,
            time: DateTime.utc(2026, 1, 1, 0, 1),
          ),
        ],
      );
      final csv = SurveyRepository().toCsv(session);
      expect(csv, contains('"Test ""north"""'));
      expect(csv, contains('"cell","response_pct","scan_mode"'));
      expect(csv, contains('"9","42","MANUAL_MAG","MAGNETOMETER ONLY"'));
      expect(csv, contains('"assigned_profile_id","profile_label_source"'));
      expect(csv, contains('"1","MANUAL_LABEL"'));
      expect(csv, contains('"#2EC4B6"'));
      expect(csv, contains('"RM3100-SPI"'));
      expect(csv, contains('"0.02","0.1","-0.2","0.3"'));
    });
  });
}
