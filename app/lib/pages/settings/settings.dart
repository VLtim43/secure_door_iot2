import 'package:flutter/material.dart';

import '../../door_api.dart';

class SettingsPage extends StatefulWidget {
  const SettingsPage({super.key, this.doorId});

  final String? doorId;

  @override
  State<SettingsPage> createState() => _SettingsPageState();
}

class _SettingsPageState extends State<SettingsPage> {
  bool _totp = false;
  bool _pin = false;
  bool _loaded = false;
  bool _busy = false;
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
      final methods = await DoorApi.accessMethods(
        widget.doorId!,
        methods: save ? ['rfid', if (_totp) 'totp', if (_pin) 'pin'] : null,
      );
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

  @override
  Widget build(BuildContext context) {
    if (widget.doorId == null) {
      return const Center(
        child: Text('Pair a door to change access settings.'),
      );
    }
    if (_busy && !_loaded) {
      return const Center(child: CircularProgressIndicator());
    }
    return ListView(
      padding: const EdgeInsets.all(24),
      children: [
        Text('Access methods', style: Theme.of(context).textTheme.titleLarge),
        const SwitchListTile(title: Text('RFID'), value: true, onChanged: null),
        SwitchListTile(
          title: const Text('TOTP'),
          value: _totp,
          onChanged: !_loaded || _busy
              ? null
              : (value) => setState(() {
                  _totp = value;
                  _message = null;
                }),
        ),
        SwitchListTile(
          title: const Text('Numeric password'),
          value: _pin,
          onChanged: !_loaded || _busy
              ? null
              : (value) => setState(() {
                  _pin = value;
                  _message = null;
                }),
        ),
        const SizedBox(height: 12),
        FilledButton(
          onPressed: _busy ? null : () => _syncSettings(save: _loaded),
          child: Text(!_loaded ? 'Retry' : (_busy ? 'Saving…' : 'Save')),
        ),
        if (_message != null) Text(_message!),
      ],
    );
  }
}
