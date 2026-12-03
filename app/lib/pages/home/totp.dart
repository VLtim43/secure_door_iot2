import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_dotenv/flutter_dotenv.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:http/http.dart' as http;
import 'package:mobile_scanner/mobile_scanner.dart';
import 'package:otp/otp.dart';

const _periodMs = 30000;
const _secretKey = 'totp_secret';

abstract class TotpSecretStore {
  Future<String?> read();
  Future<void> write(String secret);
}

class SecureTotpSecretStore implements TotpSecretStore {
  const SecureTotpSecretStore();

  static const _storage = FlutterSecureStorage();

  @override
  Future<String?> read() => _storage.read(key: _secretKey);

  @override
  Future<void> write(String secret) =>
      _storage.write(key: _secretKey, value: secret);
}

class TOTPpage extends StatefulWidget {
  const TOTPpage({
    super.key,
    this.client,
    this.qrUrl,
    this.secretStore = const SecureTotpSecretStore(),
  });

  final http.Client? client;
  final String? qrUrl;
  final TotpSecretStore secretStore;

  @override
  State<TOTPpage> createState() => _TOTPpageState();
}

class _TOTPpageState extends State<TOTPpage> {
  final _secretInput = TextEditingController();
  Timer? _timer;
  String? _secret;
  String? _error;
  bool _syncing = false;
  bool _awaitingSecret = false;

  @override
  void initState() {
    super.initState();
    _loadSecret();
  }

  Future<void> _loadSecret() async {
    try {
      final secret = await widget.secretStore.read();
      if (!mounted || secret == null) return;
      setState(() => _secret = secret);
      _startTimer();
    } catch (error) {
      if (mounted) setState(() => _error = 'Could not load saved code: $error');
    }
  }

  void _startTimer() {
    _timer ??= Timer.periodic(const Duration(milliseconds: 250), (_) {
      if (mounted) setState(() {});
    });
  }

  Future<void> _sync() async {
    final qrUrl = widget.qrUrl ?? dotenv.env['QR_URL'] ?? '';
    if (qrUrl.isEmpty) {
      setState(() => _error = 'Set QR_URL in app/.env to the backend /qr URL.');
      return;
    }

    setState(() {
      _syncing = true;
      _error = null;
    });

    final client = widget.client ?? http.Client();
    try {
      final response = await client.post(Uri.parse(qrUrl));
      if (response.statusCode != 202) {
        throw Exception('Sync failed (HTTP ${response.statusCode})');
      }

      if (!mounted) return;
      setState(() => _awaitingSecret = true);
      if (_canScan(context)) await _scan();
    } catch (error) {
      if (mounted) setState(() => _error = '$error');
    } finally {
      if (widget.client == null) client.close();
      if (mounted) setState(() => _syncing = false);
    }
  }

  bool _canScan(BuildContext context) =>
      Theme.of(context).platform == TargetPlatform.android ||
      Theme.of(context).platform == TargetPlatform.iOS;

  Future<void> _scan() async {
    final value = await Navigator.of(
      context,
    ).push<String>(MaterialPageRoute(builder: (_) => const _SecretScanner()));
    if (value != null && mounted) await _saveSecret(value);
  }

  Future<void> _saveSecret(String value) async {
    final secret = value.trim().toUpperCase();
    if (!RegExp(r'^[A-Z2-7]{16}$').hasMatch(secret)) {
      setState(() => _error = 'Enter the 16-character code shown on the door.');
      return;
    }

    setState(() => _error = null);
    try {
      await widget.secretStore.write(secret);
      if (!mounted) return;
      setState(() {
        _secret = secret;
        _awaitingSecret = false;
      });
      _startTimer();
    } catch (error) {
      if (mounted) setState(() => _error = 'Could not save code: $error');
    }
  }

  @override
  void dispose() {
    _timer?.cancel();
    _secretInput.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    if (_secret != null) return _buildCode(context, _secret!);

    return Center(
      child: SingleChildScrollView(
        padding: const EdgeInsets.all(24),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (!_awaitingSecret)
              FilledButton(
                onPressed: _syncing ? null : _sync,
                child: Text(_syncing ? 'Syncing...' : 'Sync device'),
              ),
            if (_awaitingSecret) ...[
              const Text(
                'Scan the QR code on the door or paste its 16-character code.',
                textAlign: TextAlign.center,
              ),
              const SizedBox(height: 16),
              if (_canScan(context))
                OutlinedButton(
                  onPressed: _scan,
                  child: const Text('Scan QR code'),
                ),
              TextField(
                controller: _secretInput,
                decoration: const InputDecoration(
                  labelText: 'Secret from door',
                ),
                textCapitalization: TextCapitalization.characters,
                autocorrect: false,
                enableSuggestions: false,
                onSubmitted: _saveSecret,
              ),
              const SizedBox(height: 12),
              FilledButton(
                onPressed: () => _saveSecret(_secretInput.text),
                child: const Text('Use code'),
              ),
            ],
            if (_error != null)
              Padding(
                padding: const EdgeInsets.all(16),
                child: Text(_error!, textAlign: TextAlign.center),
              ),
          ],
        ),
      ),
    );
  }

  Widget _buildCode(BuildContext context, String secret) {
    final now = DateTime.now().millisecondsSinceEpoch;
    final elapsed = now % _periodMs;
    final secondsLeft = (_periodMs - elapsed + 999) ~/ 1000;
    final code = OTP.generateTOTPCodeString(
      secret,
      now,
      interval: 30,
      length: 6,
      algorithm: Algorithm.SHA1,
    );

    return Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 220),
            child: AspectRatio(
              aspectRatio: 1,
              child: Stack(
                alignment: Alignment.center,
                children: [
                  SizedBox.expand(
                    child: Transform.rotate(
                      angle: math.pi / 2,
                      child: CircularProgressIndicator(
                        value: 1 - elapsed / _periodMs,
                        strokeWidth: 18,
                        strokeCap: StrokeCap.round,
                        color: Colors.cyan,
                        backgroundColor: Colors.grey.shade300,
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
          ),
          const SizedBox(height: 32),
          const Text('Your code'),
          SelectableText(
            '${code.substring(0, 3)} ${code.substring(3)}',
            style: Theme.of(context).textTheme.headlineLarge,
          ),
        ],
      ),
    );
  }
}

class _SecretScanner extends StatefulWidget {
  const _SecretScanner();

  @override
  State<_SecretScanner> createState() => _SecretScannerState();
}

class _SecretScannerState extends State<_SecretScanner> {
  bool _detected = false;

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: const Text('Scan door QR code')),
      body: MobileScanner(
        onDetect: (capture) {
          if (_detected || capture.barcodes.isEmpty) return;
          final value = capture.barcodes.first.rawValue;
          if (value == null) return;
          _detected = true;
          Navigator.of(context).pop(value);
        },
      ),
    );
  }
}
