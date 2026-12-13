// ignore_for_file: deprecated_member_use

import 'dart:math' as math;

import 'package:flutter/material.dart';

class SignalPainter extends CustomPainter {
  const SignalPainter(this.values, {required this.bars, required this.color});
  final List<double> values;
  final bool bars;
  final Color color;
  @override
  void paint(Canvas canvas, Size size) {
    final grid = Paint()
      ..color = Colors.white12
      ..strokeWidth = 1;
    for (var i = 1; i < 4; i++) {
      canvas.drawLine(
        Offset(0, size.height * i / 4),
        Offset(size.width, size.height * i / 4),
        grid,
      );
    }
    if (values.isEmpty) return;
    if (bars) {
      final w = size.width / values.length;
      for (var i = 0; i < values.length; i++) {
        final h = values[i].clamp(0, 100) / 100 * size.height;
        canvas.drawRRect(
          RRect.fromRectAndRadius(
            Rect.fromLTWH(i * w + 1, size.height - h, math.max(1, w - 2), h),
            const Radius.circular(2),
          ),
          Paint()..color = color.withValues(alpha: .85),
        );
      }
      return;
    }
    final path = Path();
    for (var i = 0; i < values.length; i++) {
      final p = Offset(
        i * size.width / math.max(1, values.length - 1),
        size.height * (1 - values[i].clamp(0, 100) / 100),
      );
      if (i == 0) {
        path.moveTo(p.dx, p.dy);
      } else {
        path.lineTo(p.dx, p.dy);
      }
    }
    canvas.drawPath(
      path,
      Paint()
        ..color = color
        ..strokeWidth = 2.5
        ..style = PaintingStyle.stroke
        ..strokeJoin = StrokeJoin.round,
    );
  }

  @override
  bool shouldRepaint(covariant SignalPainter old) =>
      old.values != values || old.bars != bars || old.color != color;
}

class SurveyPainter extends CustomPainter {
  const SurveyPainter(
    this.values,
    this.occupied,
    this.cellColors,
    this.selected, {
    this.surface = false,
    this.rotationX = .72,
    this.rotationY = -.62,
    this.zoom = 1,
  });

  final List<double> values;
  final List<bool> occupied;
  final List<Color?> cellColors;
  final int selected;
  final bool surface;
  final double rotationX, rotationY;
  final double zoom;

  @override
  void paint(Canvas canvas, Size size) {
    if (surface) {
      _paintSurface(canvas, size);
    } else {
      _paintHeatmap(canvas, size);
    }
  }

  Color _baseColor(int index) => cellColors[index] ?? const Color(0xFF2A4140);

  void _paintHeatmap(Canvas canvas, Size size) {
    final cellW = size.width / 8, cellH = size.height / 8;
    for (var i = 0; i < 64; i++) {
      final rect = Rect.fromLTWH(
        (i % 8) * cellW + 2,
        (i ~/ 8) * cellH + 2,
        cellW - 4,
        cellH - 4,
      );
      final t = occupied[i] ? (values[i].clamp(0, 100) / 100).toDouble() : 0.0;
      final base = _baseColor(i);
      final fill = occupied[i]
          ? Color.lerp(const Color(0xFF263534), base, .45 + .55 * t)!
          : const Color(0xFF192827);
      canvas.drawRRect(
        RRect.fromRectAndRadius(rect, const Radius.circular(6)),
        Paint()
          ..color = fill.withValues(alpha: occupied[i] ? .45 + .48 * t : .78),
      );
      final outline = Paint()
        ..color = i == selected ? const Color(0xFFE39A62) : Colors.white12
        ..style = PaintingStyle.stroke
        ..strokeWidth = i == selected ? 2.5 : 1;
      canvas.drawRRect(
        RRect.fromRectAndRadius(rect, const Radius.circular(6)),
        outline,
      );
      if (occupied[i]) {
        final text = TextPainter(
          text: TextSpan(
            text: '${values[i].round()}%',
            style: const TextStyle(
              color: Colors.white,
              fontSize: 10,
              fontWeight: FontWeight.w600,
            ),
          ),
          textDirection: TextDirection.ltr,
        )..layout(maxWidth: cellW - 8);
        text.paint(
          canvas,
          Offset(
            rect.center.dx - text.width / 2,
            rect.center.dy - text.height / 2,
          ),
        );
      }
    }
  }

  void _paintSurface(Canvas canvas, Size size) {
    final scale = math.min(size.width * .082, size.height * .075) * zoom;
    final origin = Offset(size.width * .5, size.height * .54);
    final cosY = math.cos(rotationY), sinY = math.sin(rotationY);
    final cosX = math.cos(rotationX), sinX = math.sin(rotationX);

    Offset project(double x, double y, double z) {
      final rx = x * cosY + z * sinY;
      final rz = -x * sinY + z * cosY;
      final ry = y * cosX - rz * sinX;
      final rz2 = y * sinX + rz * cosX;
      return Offset(
        origin.dx + rx * scale,
        origin.dy + ry * scale - rz2 * scale * 1.5,
      );
    }

    // Sort cells back-to-front in the isometric grid before painting.
    for (var sum = 14; sum >= 0; sum--) {
      for (var y = 7; y >= 0; y--) {
        final x = sum - y;
        if (x < 0 || x > 7) continue;
        final i = y * 8 + x;
        final t = occupied[i]
            ? (values[i].clamp(0, 100) / 100).toDouble()
            : 0.0;
        final z = occupied[i] ? .04 + t * .88 : 0.0;
        final a = project(x - 3.5, y - 3.5, z);
        final b = project(x + 1 - 3.5, y - 3.5, z);
        final c = project(x + 1 - 3.5, y + 1 - 3.5, z);
        final d = project(x - 3.5, y + 1 - 3.5, z);
        final path = Path()
          ..moveTo(a.dx, a.dy)
          ..lineTo(b.dx, b.dy)
          ..lineTo(c.dx, c.dy)
          ..lineTo(d.dx, d.dy)
          ..close();
        final fill = occupied[i]
            ? Color.lerp(const Color(0xFF263534), _baseColor(i), .48 + .5 * t)!
            : const Color(0xFF192827);
        canvas.drawPath(
          path,
          Paint()
            ..color = fill.withValues(alpha: occupied[i] ? .5 + .45 * t : .75),
        );
        canvas.drawPath(
          path,
          Paint()
            ..color = i == selected ? const Color(0xFFFFB36C) : Colors.white30
            ..style = PaintingStyle.stroke
            ..strokeWidth = i == selected ? 2 : .8,
        );
        if (occupied[i]) {
          final label = TextPainter(
            text: TextSpan(
              text: '${values[i].round()}',
              style: const TextStyle(
                color: Colors.white,
                fontSize: 9,
                fontWeight: FontWeight.bold,
              ),
            ),
            textDirection: TextDirection.ltr,
          )..layout();
          final center = project(x - 3, y - 3, z + .015);
          label.paint(
            canvas,
            Offset(center.dx - label.width / 2, center.dy - label.height / 2),
          );
        }
      }
    }
    final text = TextPainter(
      text: const TextSpan(
        text: 'RELATIVE RESPONSE · DRAG ROTATE · PINCH ZOOM / TWIST',
        style: TextStyle(color: Colors.white70, fontSize: 9, letterSpacing: .6),
      ),
      textDirection: TextDirection.ltr,
    )..layout(maxWidth: size.width);
    text.paint(canvas, Offset(4, size.height - 16));
  }

  @override
  bool shouldRepaint(covariant SurveyPainter old) =>
      old.values != values ||
      old.occupied != occupied ||
      old.cellColors != cellColors ||
      old.selected != selected ||
      old.surface != surface ||
      old.rotationX != rotationX ||
      old.rotationY != rotationY ||
      old.zoom != zoom;
}
