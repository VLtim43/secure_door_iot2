import 'package:flutter/material.dart';

import '../../door_api.dart';
import '../../debug_demo.dart';
import '../home/totp_enrollment.dart';

class SettingsPage extends StatefulWidget {
  const SettingsPage({super.key, this.doorId, this.onDeletePairing});

  final String? doorId;
  final VoidCallback? onDeletePairing;

  @override
  State<SettingsPage> createState() => _SettingsPageState();
}

class _SettingsPageState extends State<SettingsPage> {
  bool _totp = false;
  bool _pin = false;
  bool _loaded = false;
  bool _busy = false;
  bool _totpConfigured = false;
  String? _message;

  @override
  void initState() {
    super.initState();
    if (widget.doorId != null) _syncSettings();
  }

  // Load the saved policy or submit the three switches in their fixed order.
  Future<void> _syncSettings({bool save = false}) async {
    setState(() {
      _busy = true;
      _message = null;
    });
    try {
      _totpConfigured = await _hasTotpConfigured();
      final List<String> methods;
      if (DebugDemo.enabled) {
        if (save) {
          DebugDemo.totp = _totp;
          DebugDemo.pin = _pin;
        }
        methods = [
          'rfid',
          if (DebugDemo.totp) 'totp',
          if (DebugDemo.pin) 'pin',
        ];
      } else {
        methods = await DoorApi.accessMethods(
          widget.doorId!,
          methods: save ? ['rfid', if (_totp) 'totp', if (_pin) 'pin'] : null,
        );
      }
      if (!mounted) return;
      setState(() {
        _totp = methods.contains('totp');
        _pin = methods.contains('pin');
        _loaded = true;
        _message = save ? 'Settings saved.' : null;
      });
    } on StateError catch (error) {
      if (mounted) {
        setState(() {
          _message = error.message == 'not found'
              ? 'Access settings unavailable.'
              : error.message;
        });
      }
    } catch (_) {
      if (mounted) {
        setState(() => _message = 'Could not load or save settings.');
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  // Check the same secret the TOTP page uses for offline codes.
  Future<bool> _hasTotpConfigured() async {
    if (DebugDemo.enabled) return DebugDemo.secret != null;
    final secret = await DoorApi.storage.read(
      key: 'totp_secret_${widget.doorId}',
    );
    return secret != null && totpSecretPattern.hasMatch(secret);
  }

  Future<void> _changeTotp(bool value) async {
    if (value) {
      _totpConfigured = await _hasTotpConfigured();
    }
    if (!mounted) return;
    if (value && !_totpConfigured) {
      setState(() {
        _message = 'Set up TOTP first in the TOTP tab.';
      });
      return;
    }
    setState(() {
      _totp = value;
      _message = null;
    });
  }

  @override
  Widget build(BuildContext context) {
    if (widget.doorId == null) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(24),
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 440),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(
                  Icons.tune_outlined,
                  size: 48,
                  color: Theme.of(context).colorScheme.primary,
                ),
                const SizedBox(height: 20),
                Text(
                  'Access settings',
                  style: Theme.of(context).textTheme.headlineSmall,
                ),
                const SizedBox(height: 8),
                const Text(
                  'Pair a door to change access settings.',
                  textAlign: TextAlign.center,
                ),
              ],
            ),
          ),
        ),
      );
    }
    if (_busy && !_loaded) {
      return const Center(child: CircularProgressIndicator());
    }
    return Center(
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 520),
        child: ListView(
          padding: const EdgeInsets.all(24),
          children: [
            Text(
              'Access methods',
              style: Theme.of(context).textTheme.headlineMedium
                  ?.copyWith(fontWeight: FontWeight.w700),
            ),
            const SizedBox(height: 8),
            Text(
              'Choose how you want to access your door.',
              style: Theme.of(context).textTheme.bodyMedium,
            ),
            const SizedBox(height: 24),
            Card(
              child: Column(
                children: [
                  const SwitchListTile(
                    secondary: Icon(Icons.contactless_outlined),
                    title: Text('RFID'),
                    subtitle: Text('Always required'),
                    value: true,
                    onChanged: null,
                  ),
                  SwitchListTile(
                    secondary: const Icon(Icons.password_outlined),
                    title: const Text('TOTP'),
                    subtitle: const Text('Rotating one-time code'),
                    value: _totp,
                    onChanged: !_loaded || _busy ? null : _changeTotp,
                  ),
                  SwitchListTile(
                    secondary: const Icon(Icons.pin_outlined),
                    title: const Text('Numeric password'),
                    value: _pin,
                    onChanged:
                        !_loaded || _busy || (!DebugDemo.enabled && !_pin)
                        ? null
                        : (value) => setState(() {
                            _pin = value;
                            _message = null;
                          }),
                  ),
                ],
              ),
            ),
            const SizedBox(height: 20),
            FilledButton(
              onPressed: _busy ? null : () => _syncSettings(save: _loaded),
              child: Text(!_loaded ? 'Retry' : (_busy ? 'Saving…' : 'Save')),
            ),
            if (_message != null) ...[
              const SizedBox(height: 12),
              Text(_message!, textAlign: TextAlign.center),
            ],
            if (widget.onDeletePairing != null) ...[
              const SizedBox(height: 32),
              Text(
                'DEVICE',
                style: Theme.of(context).textTheme.labelMedium?.copyWith(
                  color: Theme.of(context).colorScheme.primary,
                  fontWeight: FontWeight.w700,
                  letterSpacing: 1.2,
                ),
              ),
              const SizedBox(height: 12),
              Card(
                child: ListTile(
                  leading: const Icon(Icons.door_front_door_outlined),
                  title: const Text('Paired door'),
                  subtitle: Text(widget.doorId!),
                ),
              ),
              const SizedBox(height: 16),
              OutlinedButton.icon(
                onPressed: _busy ? null : widget.onDeletePairing,
                icon: const Icon(Icons.link_off_rounded),
                label: const Text('Delete pairing'),
              ),
            ],
          ],
        ),
      ),
    );
  }
}
