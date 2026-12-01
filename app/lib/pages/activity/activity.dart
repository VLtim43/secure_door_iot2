import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

class ActivityPage extends StatelessWidget {
  const ActivityPage({super.key});

  @override
  Widget build(BuildContext context) {
    return const Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Padding(padding: EdgeInsets.only(bottom: 40), child: CountdownRing()),
          Text('Your Code is:'),
          Text("884 310"),
        ],
      ),
    );
  }
}

class CountdownRing extends StatefulWidget {
  const CountdownRing({super.key});

  @override
  State<CountdownRing> createState() => _CountdownRingState();
}

class _CountdownRingState extends State<CountdownRing> {
  late final Timer timer;

  @override
  void initState() {
    super.initState();
    timer = Timer.periodic(
      const Duration(milliseconds: 100),
      (_) => setState(() {}),
    );
  }

  @override
  void dispose() {
    timer.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final elapsed = DateTime.now().millisecondsSinceEpoch % 30000;
    final secondsLeft = (30000 - elapsed + 999) ~/ 1000;

    return ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: 300),
      child: AspectRatio(
        aspectRatio: 1,
        child: Stack(
          alignment: Alignment.center,
          children: [
            SizedBox.expand(
              child: Transform.rotate(
                angle: math.pi / 2,
                child: CircularProgressIndicator(
                  value: 1 - elapsed / 30000, // how full the ring is: 0.0–1.0
                  strokeWidth: 24, // ring thickness
                  strokeCap: StrokeCap.round, // rounded end
                  color: Colors.cyan, // moving part
                  backgroundColor: Colors.grey.shade300, // track behind it
                ),
              ),
            ),
            Text(
              '$secondsLeft',
              style: Theme.of(context).textTheme.displayMedium,
            ),
          ],
        ),
      ),
    );
  }
}
