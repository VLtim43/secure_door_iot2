import 'dart:async';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:flutter/material.dart';

import '../../door_api.dart';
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
  bool _loading = true;
  bool _requesting = false;
  String? _error;

  String get _secretKey => 'totp_secret_${widget.doorId}';

  @override
  void initState() {
    super.initState();
    _loadSecret();
  }

  @override
  void dispose() {
    _timer?.cancel();
    super.dispose();
  }

  Future<void> _loadSecret() async {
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
    });
    try {
      await DoorApi.requestTotp(widget.doorId);
      if (!mounted) return;
      final secret = await Navigator.push<String>(
        context,
        MaterialPageRoute(builder: (_) => const TotpEnrollmentPage()),
      );
      if (secret == null || !mounted) return;
      final hmac = _decodeSecret(secret);
      final step = DateTime.now().millisecondsSinceEpoch ~/ _periodMs;
      await DoorApi.confirmTotp(_code(hmac, step));
      await DoorApi.storage.write(key: _secretKey, value: secret);
      if (mounted) _startTimer(hmac);
    } on StateError catch (error) {
      if (mounted) setState(() => _error = error.message);
    } catch (_) {
      if (mounted) setState(() => _error = 'Could not complete TOTP setup.');
    } finally {
      if (mounted) setState(() => _requesting = false);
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
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            FilledButton(
              onPressed: _requesting ? null : _requestTotp,
              child: Text(_requesting ? 'Requesting…' : 'Request TOTP'),
            ),
            if (_error != null) Text(_error!, textAlign: TextAlign.center),
          ],
        ),
      );
    }

    final now = DateTime.now().millisecondsSinceEpoch;
    final remaining = _periodMs - now % _periodMs;
    return Center(
      child: SizedBox.square(
        dimension: 200,
        child: Stack(
          alignment: Alignment.center,
          children: [
            Positioned.fill(
              child: CircularProgressIndicator(
                value: remaining / _periodMs,
                strokeWidth: 6,
                semanticsLabel: 'Time remaining',
              ),
            ),
            Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Text(
                  _code(hmac, now ~/ _periodMs),
                  style: Theme.of(context).textTheme.displaySmall,
                ),
                Text('${(remaining / 1000).ceil()} s'),
              ],
            ),
          ],
        ),
      ),
    );
  }
}
