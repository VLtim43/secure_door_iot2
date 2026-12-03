import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_dotenv/flutter_dotenv.dart';
import 'package:http/http.dart' as http;
import 'package:otp/otp.dart';

const _developmentSecret = 'JBSWY3DPEHPK3PXP';
const _periodMs = 30000;

class TOTPpage extends StatefulWidget {
  const TOTPpage({super.key, this.client, this.qrUrl});

  final http.Client? client;
  final String? qrUrl;

  @override
  State<TOTPpage> createState() => _TOTPpageState();
}

class _TOTPpageState extends State<TOTPpage> {
  Timer? _timer;
  bool _syncing = false;
  bool _synced = false;
  String? _error;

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
      _timer = Timer.periodic(
        const Duration(milliseconds: 250),
        (_) => setState(() {}),
      );

      setState(() => _synced = true);
    } catch (error) {
      if (mounted) setState(() => _error = '$error');
    } finally {
      if (widget.client == null) client.close();
      if (mounted) setState(() => _syncing = false);
    }
  }

  @override
  void dispose() {
    _timer?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    if (!_synced) {
      return Center(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            FilledButton(
              onPressed: _syncing ? null : _sync,
              child: Text(_syncing ? 'Syncing...' : 'Sync device'),
            ),
            if (_error != null)
              Padding(
                padding: const EdgeInsets.all(16),
                child: Text(_error!, textAlign: TextAlign.center),
              ),
          ],
        ),
      );
    }

    final now = DateTime.now().millisecondsSinceEpoch;
    final elapsed = now % _periodMs;
    final secondsLeft = (_periodMs - elapsed + 999) ~/ 1000;
    final code = OTP.generateTOTPCodeString(
      _developmentSecret,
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
