import 'package:flutter/material.dart';

class PairDevicePage extends StatelessWidget {
  const PairDevicePage({super.key, required this.onPaired});

  // Backend confirmation will call this with the claimed door ID.
  final Future<void> Function(String doorId) onPaired;

  @override
  Widget build(BuildContext context) {
    return Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          const Text('No door paired'),
          const SizedBox(height: 12),
          const Text('Double-click the door button to show a setup code.'),
          const SizedBox(height: 8),
          const Text('Entering the code in the app is not available yet.'),
          const SizedBox(height: 12),
          ElevatedButton(onPressed: null, child: const Text('Pair device')),
        ],
      ),
    );
  }
}
