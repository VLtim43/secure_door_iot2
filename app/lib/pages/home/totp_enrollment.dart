import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:mobile_scanner/mobile_scanner.dart';

import '../../debug_demo.dart';

final totpSecretPattern = RegExp(r'^[A-Z2-7]{8}$');

class TotpEnrollmentPage extends StatefulWidget {
  const TotpEnrollmentPage({super.key});

  @override
  State<TotpEnrollmentPage> createState() => _TotpEnrollmentPageState();
}

class _TotpEnrollmentPageState extends State<TotpEnrollmentPage> {
  final _input = TextEditingController(
    text: DebugDemo.enabled ? DebugDemo.sampleSecret : '',
  );
  final _cameraAvailable =
      !DebugDemo.enabled && defaultTargetPlatform == TargetPlatform.android;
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
                      child: ConstrainedBox(
                        constraints: const BoxConstraints(maxWidth: 440),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.stretch,
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Icon(
                              Icons.key_outlined,
                              size: 40,
                              color: Theme.of(context).colorScheme.primary,
                            ),
                            const SizedBox(height: 20),
                            Text(
                              'Enter your secret',
                              style: Theme.of(context).textTheme.headlineSmall,
                            ),
                            const SizedBox(height: 8),
                            Text(
                              DebugDemo.enabled
                                  ? 'Sample secret is filled in. Save it to preview rotating codes.'
                                  : 'Press IR Left on the door to show the secret.',
                            ),
                            const SizedBox(height: 24),
                            const Text('TOTP secret'),
                            const SizedBox(height: 8),
                            TextField(
                              controller: _input,
                              textCapitalization: TextCapitalization.characters,
                              maxLength: 8,
                              decoration: InputDecoration(
                                hintText: 'Enter the secret',
                                errorText: _error,
                              ),
                              onSubmitted: _finish,
                            ),
                            const SizedBox(height: 16),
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
