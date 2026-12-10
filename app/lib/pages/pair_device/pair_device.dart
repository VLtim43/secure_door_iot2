import 'package:flutter/material.dart';

import '../../door_api.dart';
import '../../debug_demo.dart';

class PairDevicePage extends StatefulWidget {
  const PairDevicePage({super.key, required this.onPaired});

  final ValueChanged<String> onPaired;

  @override
  State<PairDevicePage> createState() => _PairDevicePageState();
}

class _PairDevicePageState extends State<PairDevicePage> {
  final _code = TextEditingController(
    text: DebugDemo.enabled ? DebugDemo.pairingCode : '',
  );
  bool _sending = false;
  String? _error;

  @override
  void dispose() {
    _code.dispose();
    super.dispose();
  }

  // Send the OLED code and unlock the paired screens after acceptance.
  Future<void> _pair() async {
    if (_sending) return;
    final code = _code.text.trim().toUpperCase();
    if (!RegExp(r'^[A-HJ-NP-Z2-9]{1,8}$').hasMatch(code)) {
      setState(() => _error = 'Enter the code shown on the door.');
      return;
    }
    setState(() {
      _sending = true;
      _error = null;
    });
    try {
      if (DebugDemo.enabled) {
        widget.onPaired(DebugDemo.doorId);
        return;
      }
      final doorId = await DoorApi.pair(code);
      if (!mounted) return;
      widget.onPaired(doorId);
    } on StateError catch (error) {
      if (mounted) setState(() => _error = error.message);
    } catch (_) {
      if (mounted) setState(() => _error = 'Could not finish pairing.');
    } finally {
      if (mounted) setState(() => _sending = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    return Center(
      child: SingleChildScrollView(
        padding: const EdgeInsets.all(24),
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 440),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            mainAxisSize: MainAxisSize.min,
            children: [
              Align(
                alignment: Alignment.centerLeft,
                child: Icon(
                  Icons.door_front_door_outlined,
                  size: 40,
                  color: Theme.of(context).colorScheme.primary,
                ),
              ),
              const SizedBox(height: 20),
              Text(
                'Connect your door',
                style: Theme.of(context).textTheme.headlineSmall,
              ),
              const SizedBox(height: 8),
              Text(
                DebugDemo.enabled
                    ? 'Preview pairing without a door or backend. The sample code is already filled in.'
                    : 'Press the door button once, then enter the setup code shown on its display.',
                style: Theme.of(context).textTheme.bodyMedium,
              ),
              const SizedBox(height: 28),
              const Text('Door setup code'),
              const SizedBox(height: 8),
              TextField(
                controller: _code,
                enabled: !_sending,
                textCapitalization: TextCapitalization.characters,
                decoration: InputDecoration(
                  hintText: 'Enter the code',
                  prefixIcon: const Icon(Icons.key_outlined),
                  errorText: _error,
                  errorMaxLines: 3,
                ),
                onSubmitted: (_) => _pair(),
              ),
              const SizedBox(height: 16),
              FilledButton(
                onPressed: _sending ? null : _pair,
                child: Text(_sending ? 'Pairing…' : 'Pair device'),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
