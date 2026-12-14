import 'dart:async';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:flutter/material.dart';

import '../../door_api.dart';
import '../../debug_demo.dart';
import 'totp_enrollment.dart';

class TotpPage extends StatefulWidget {
  const TotpPage({super.key, required this.doorId});

  final String doorId;

  @override
  State<TotpPage> createState() => _TotpPageState();
}

class _TotpPageState extends State<TotpPage> {
  static const _periodMs = 30000;
  static const _alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';

  Hmac? _hmac;
  Timer? _timer;
  Timer? _setupPollTimer;
  bool _loading = true;
  bool _requesting = false;
  bool _revoking = false;
  bool _setupPending = false;
  bool _checkingSetup = false;
  String? _pendingSecret;
  String? _error;
  String? _message;

  String get _secretKey => 'totp_secret_${widget.doorId}';

  @override
  void initState() {
    super.initState();
    _loadSecret();
  }

  @override
  void dispose() {
    _timer?.cancel();
    _setupPollTimer?.cancel();
    super.dispose();
  }

  Future<void> _loadSecret() async {
    if (DebugDemo.enabled) {
      final secret = DebugDemo.secret;
      if (secret != null) _startTimer(_decodeSecret(secret));
      setState(() => _loading = false);
      return;
    }
    try {
      final secret = await DoorApi.storage.read(key: _secretKey);
      if (!mounted) return;
      if (secret != null && totpSecretPattern.hasMatch(secret)) {
        _startTimer(_decodeSecret(secret));
      }
    } catch (_) {
      if (mounted) setState(() => _error = 'Could not load the saved secret.');
    } finally {
      if (mounted) setState(() => _loading = false);
    }
  }

  // Collect the secret, confirm the first code, then save it for offline use.
  Future<void> _requestTotp() async {
    if (_requesting) return;
    setState(() {
      _requesting = true;
      _error = null;
      _message = null;
    });
    try {
      if (!DebugDemo.enabled) await DoorApi.requestTotp(widget.doorId);
      if (!mounted) return;
      final secret = await Navigator.push<String>(
        context,
        MaterialPageRoute(builder: (_) => const TotpEnrollmentPage()),
      );
      if (secret == null || !mounted) return;
      final hmac = _decodeSecret(secret);
      _startTimer(hmac);
      if (DebugDemo.enabled) {
        DebugDemo.secret = secret;
      } else {
        _pendingSecret = secret;
        setState(() => _setupPending = true);
        await DoorApi.totpReady(widget.doorId);
        if (mounted) _startSetupPolling();
      }
    } on StateError catch (error) {
      _timer?.cancel();
      if (mounted) {
        setState(() {
          _error = error.message;
          _setupPending = false;
          _pendingSecret = null;
          _hmac = null;
        });
      }
    } catch (_) {
      _timer?.cancel();
      if (mounted) {
        setState(() {
          _error = 'Could not complete TOTP setup.';
          _setupPending = false;
          _pendingSecret = null;
          _hmac = null;
        });
      }
    } finally {
      if (mounted) setState(() => _requesting = false);
    }
  }

  void _startSetupPolling() {
    _setupPollTimer?.cancel();
    _setupPollTimer = Timer.periodic(const Duration(seconds: 1), (_) async {
      if (_checkingSetup || !_setupPending || !mounted) return;
      _checkingSetup = true;
      try {
        if (await DoorApi.totpStatus(widget.doorId)) {
          final secret = _pendingSecret;
          if (secret != null) {
            await DoorApi.storage.write(key: _secretKey, value: secret);
          }
          _setupPollTimer?.cancel();
          if (mounted) {
            setState(() {
              _setupPending = false;
              _pendingSecret = null;
              _message = 'TOTP setup complete.';
            });
          }
        }
      } catch (_) {
        // Keep waiting while the door submits the first code.
      } finally {
        _checkingSetup = false;
      }
    });
  }

  Future<void> _revokeTotp() async {
    if (_revoking) return;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Revoke TOTP?'),
        content: const Text(
          'This removes TOTP from the door and returns access to RFID-only.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context, false),
            child: const Text('Cancel'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(context, true),
            child: const Text('Revoke'),
          ),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;
    setState(() {
      _revoking = true;
      _error = null;
    });
    try {
      if (DebugDemo.enabled) {
        DebugDemo.secret = null;
        DebugDemo.totp = false;
      } else {
        await DoorApi.revokeTotp(widget.doorId);
        await DoorApi.storage.delete(key: _secretKey);
      }
      _timer?.cancel();
      _setupPollTimer?.cancel();
      if (mounted) {
        setState(() {
          _hmac = null;
          _setupPending = false;
          _pendingSecret = null;
          _message = 'TOTP revoked. RFID-only access is active.';
        });
      }
    } on StateError catch (error) {
      if (mounted) setState(() => _error = error.message);
    } catch (_) {
      if (mounted) setState(() => _error = 'Could not revoke TOTP.');
    } finally {
      if (mounted) setState(() => _revoking = false);
    }
  }

  // Decode eight Base32 characters into the same five key bytes as Go.
  Hmac _decodeSecret(String secret) {
    var encoded = 0;
    for (final character in secret.split('')) {
      encoded = (encoded << 5) | _alphabet.indexOf(character);
    }
    final bytes = ByteData(8)..setUint64(0, encoded);
    return Hmac(sha1, bytes.buffer.asUint8List(3));
  }

  void _startTimer(Hmac hmac) {
    setState(() => _hmac = hmac);
    _timer = Timer.periodic(const Duration(milliseconds: 200), (_) {
      setState(() {});
    });
  }

  // Match the backend's 30-second HMAC-SHA1 step and six-digit truncation.
  String _code(Hmac hmac, int step) {
    final counter = ByteData(8)..setUint64(0, step);
    final digest = hmac.convert(counter.buffer.asUint8List()).bytes;
    final offset = digest.last & 15;
    final value =
        ByteData.sublistView(Uint8List.fromList(digest)).getUint32(offset) &
        0x7fffffff;
    return (value % 1000000).toString().padLeft(6, '0');
  }

  @override
  Widget build(BuildContext context) {
    final hmac = _hmac;
    if (_loading) return const Center(child: CircularProgressIndicator());
    if (hmac == null) {
      return Center(
        child: SingleChildScrollView(
          padding: const EdgeInsets.all(24),
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 440),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              mainAxisSize: MainAxisSize.min,
              children: [
                Card(
                  color: const Color(0xFF173F49),
                  child: Padding(
                    padding: const EdgeInsets.all(24),
                    child: Row(
                      children: [
                        const Icon(
                          Icons.lock_clock_outlined,
                          size: 44,
                          color: Colors.white,
                        ),
                        const SizedBox(width: 18),
                        const Expanded(
                          child: Text(
                            'Extra security,\nright on time.',
                            style: TextStyle(
                              color: Colors.white,
                              fontSize: 21,
                              fontWeight: FontWeight.w700,
                            ),
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
                const SizedBox(height: 28),
                Text(
                  'One-time codes',
                  style: Theme.of(context).textTheme.headlineMedium
                      ?.copyWith(fontWeight: FontWeight.w700),
                ),
                const SizedBox(height: 8),
                Text(
                  DebugDemo.enabled
                      ? 'Try setup with a sample secret. No backend or door is needed.'
                      : 'Set up a rotating code to use with your door.',
                ),
                const SizedBox(height: 28),
                FilledButton(
                  onPressed: _requesting ? null : _requestTotp,
                  child: Text(_requesting ? 'Requesting…' : 'Request TOTP'),
                ),
                if (_error != null) ...[
                  const SizedBox(height: 16),
                  Text(
                    _error!,
                    textAlign: TextAlign.center,
                    style: TextStyle(
                      color: Theme.of(context).colorScheme.error,
                    ),
                  ),
                ],
                if (_message != null) ...[
                  const SizedBox(height: 16),
                  Text(_message!, textAlign: TextAlign.center),
                ],
              ],
            ),
          ),
        ),
      );
    }

    final now = DateTime.now().millisecondsSinceEpoch;
    final remaining = _periodMs - now % _periodMs;
    return Center(
      child: SingleChildScrollView(
        padding: const EdgeInsets.all(24),
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 440),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(
                DebugDemo.enabled
                    ? 'DEMO CODE • NOT FOR A REAL DOOR'
                    : (_setupPending
                          ? 'TYPE THIS CODE ON THE DOOR'
                          : 'YOUR ACCESS CODE'),
                style: Theme.of(context).textTheme.labelLarge?.copyWith(
                  color: Theme.of(context).colorScheme.primary,
                  letterSpacing: 1.5,
                ),
              ),
              const SizedBox(height: 24),
              Card(
                child: Padding(
                  padding: const EdgeInsets.all(24),
                  child: SizedBox.square(
                    dimension: 210,
                    child: Stack(
                      alignment: Alignment.center,
                      children: [
                        Positioned.fill(
                          child: CircularProgressIndicator(
                            value: remaining / _periodMs,
                            strokeWidth: 6,
                            strokeCap: StrokeCap.round,
                            backgroundColor: Theme.of(context)
                                .colorScheme
                                .surfaceContainerHighest,
                            semanticsLabel: 'Time remaining',
                          ),
                        ),
                        Column(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Text(
                              _code(hmac, now ~/ _periodMs),
                              style: Theme.of(context).textTheme.displaySmall
                                  ?.copyWith(
                                    fontWeight: FontWeight.w700,
                                    letterSpacing: 2,
                                  ),
                            ),
                            const SizedBox(height: 8),
                            Text('${(remaining / 1000).ceil()} s remaining'),
                          ],
                        ),
                      ],
                    ),
                  ),
                ),
              ),
              const SizedBox(height: 32),
              Text(
                _setupPending
                    ? 'Enter this six-digit code with the IR remote, then press OK.'
                    : 'A new code appears every 30 seconds.',
                style: Theme.of(context).textTheme.bodySmall,
                textAlign: TextAlign.center,
              ),
              const SizedBox(height: 24),
              OutlinedButton.icon(
                onPressed: _revoking ? null : _revokeTotp,
                icon: const Icon(Icons.delete_outline),
                label: Text(_revoking ? 'Revoking…' : 'Revoke TOTP'),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
