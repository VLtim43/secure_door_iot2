import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:mobile_scanner/mobile_scanner.dart';

final totpSecretPattern = RegExp(r'^[A-Z2-7]{8}$');

class TotpEnrollmentPage extends StatefulWidget {
  const TotpEnrollmentPage({super.key});

  @override
  State<TotpEnrollmentPage> createState() => _TotpEnrollmentPageState();
}

class _TotpEnrollmentPageState extends State<TotpEnrollmentPage> {
  final _input = TextEditingController();
  final _cameraAvailable = defaultTargetPlatform == TargetPlatform.android;
  late bool _manual = !_cameraAvailable;
  bool _finished = false;
  String? _error;

  @override
  void dispose() {
    _input.dispose();
    super.dispose();
  }

  // Use the same Base32 input for a scan and for manual entry.
  void _finish(String value) {
    if (_finished || !mounted || ModalRoute.of(context)?.isCurrent != true) {
      return;
    }
    final secret = value.trim().toUpperCase();
    if (!totpSecretPattern.hasMatch(secret)) {
      setState(() => _error = 'Use the eight characters shown on the door.');
      return;
    }
    _finished = true;
    Navigator.pop(context, secret);
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(title: const Text('Set up TOTP')),
      body: Column(
        children: [
          Expanded(
            child: _manual
                ? Center(
                    child: SingleChildScrollView(
                      padding: const EdgeInsets.all(24),
                      child: SizedBox(
                        width: 320,
                        child: Column(
                          children: [
                            const Text('Press IR Left to show the secret.'),
                            TextField(
                              controller: _input,
                              textCapitalization: TextCapitalization.characters,
                              maxLength: 8,
                              decoration: InputDecoration(
                                labelText: 'TOTP secret',
                                errorText: _error,
                              ),
                              onSubmitted: _finish,
                            ),
                            FilledButton(
                              onPressed: () => _finish(_input.text),
                              child: const Text('Save secret'),
                            ),
                          ],
                        ),
                      ),
                    ),
                  )
                : MobileScanner(
                    onDetect: (capture) {
                      for (final barcode in capture.barcodes) {
                        if (barcode.format == BarcodeFormat.qrCode &&
                            barcode.rawValue != null) {
                          _finish(barcode.rawValue!);
                          break;
                        }
                      }
                    },
                    errorBuilder: (_, _) => const Center(
                      child: Text(
                        'Camera unavailable. Enter the secret manually.',
                      ),
                    ),
                  ),
          ),
          if (!_manual && _error != null) Text(_error!),
          if (_cameraAvailable)
            SafeArea(
              top: false,
              child: TextButton(
                onPressed: () => setState(() {
                  _manual = !_manual;
                  _error = null;
                }),
                child: Text(_manual ? 'Scan QR code' : 'Enter manually'),
              ),
            ),
        ],
      ),
    );
  }
}
