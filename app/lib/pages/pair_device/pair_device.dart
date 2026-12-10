import 'package:flutter/material.dart';

import '../../door_api.dart';

class PairDevicePage extends StatefulWidget {
  const PairDevicePage({super.key, required this.onPaired});

  final ValueChanged<String> onPaired;

  @override
  State<PairDevicePage> createState() => _PairDevicePageState();
}

class _PairDevicePageState extends State<PairDevicePage> {
  final _code = TextEditingController();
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
        child: SizedBox(
          width: 320,
          child: Column(
            children: [
              const Text('Press the door button once to show a setup code.'),
              const SizedBox(height: 16),
              TextField(
                controller: _code,
                enabled: !_sending,
                textCapitalization: TextCapitalization.characters,
                decoration: InputDecoration(
                  labelText: 'Door setup code',
                  errorText: _error,
                  errorMaxLines: 3,
                ),
                onSubmitted: (_) => _pair(),
              ),
              const SizedBox(height: 12),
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
