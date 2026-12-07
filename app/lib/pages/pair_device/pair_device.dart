import 'package:flutter/material.dart';

class PairDevicePage extends StatelessWidget {
  const PairDevicePage({super.key, required this.onPaired});

  // BLE pairing will call this with the confirmed door ID.
  final Future<void> Function(String doorId) onPaired;

  @override
  Widget build(BuildContext context) {
    return Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          const Text('No door paired'),
          const SizedBox(height: 12),
          const Text('Bluetooth pairing is not available yet.'),
          const SizedBox(height: 12),
          ElevatedButton(onPressed: null, child: const Text('Pair device')),
        ],
      ),
    );
  }
}
