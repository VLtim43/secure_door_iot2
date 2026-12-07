import 'dart:convert';
import 'dart:math';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:http/http.dart' as http;

class TOTPpage extends StatefulWidget {
  const TOTPpage({super.key});

  @override
  State<TOTPpage> createState() => _TOTPpageState();
}

class _TOTPpageState extends State<TOTPpage> {
  static const pairingUrl = String.fromEnvironment(
    'PAIRING_URL',
    defaultValue:
        'https://6y2oye3p5irygakvjj6qgekb7a0zhcqq.lambda-url.us-east-1.on.aws/',
  );
  static const storage = FlutterSecureStorage();

  final codeController = TextEditingController();
  String? deviceId;
  bool isReady = false;
  bool isSending = false;
  bool isEnteringCode = false;
  bool isSynced = false;
  String? status;

  @override
  void initState() {
    super.initState();
    loadPairing();
  }

  @override
  void dispose() {
    codeController.dispose();
    super.dispose();
  }

  // Log request progress in debug builds without exposing IDs or shared keys.
  Future<http.Response> postPairing(
    String path,
    Map<String, String> payload,
  ) async {
    final uri = Uri.parse(pairingUrl).resolve(path);
    if (kDebugMode) debugPrint('[pairing] POST ${uri.path}: sending');
    try {
      final response = await http
          .post(
            uri,
            headers: {'Content-Type': 'application/json'},
            body: jsonEncode(payload),
          )
          .timeout(const Duration(seconds: 15));
      if (kDebugMode) {
        debugPrint('[pairing] POST ${uri.path}: HTTP ${response.statusCode}');
      }
      return response;
    } catch (error) {
      if (kDebugMode) {
        debugPrint('[pairing] POST ${uri.path}: ${error.runtimeType}');
      }
      rethrow;
    }
  }

  // Keep the phone ID and confirmed shared key across app restarts.
  Future<void> loadPairing() async {
    try {
      var id = await storage.read(key: 'pairing_device_id');
      if (id == null) {
        final random = Random.secure();
        id = List.generate(
          16,
          (_) => random.nextInt(256).toRadixString(16).padLeft(2, '0'),
        ).join();
        await storage.write(key: 'pairing_device_id', value: id);
      }
      final key = await storage.read(key: 'pairing_shared_key');
      if (!mounted) return;
      setState(() {
        deviceId = id;
        isReady = true;
        isSynced = key != null;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => status = 'Secure storage unavailable.');
    }
  }

  // Ask the backend to show a new key on the door.
  Future<void> sync() async {
    if (deviceId == null || isSending) return;
    setState(() {
      isSending = true;
      status = null;
    });

    try {
      final response = await postPairing('/', {'device_id': deviceId!});
      if (!mounted) return;
      setState(() {
        isEnteringCode = response.statusCode == 202;
        status = switch (response.statusCode) {
          202 => 'Enter the code shown on the door.',
          409 => 'Pairing already active or complete.',
          _ => 'Request failed (${response.statusCode}).',
        };
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => status = 'Could not send request. Try again.');
    } finally {
      if (mounted) setState(() => isSending = false);
    }
  }

  // Confirm the manually entered code, then save the shared key on this phone.
  Future<void> confirm() async {
    if (deviceId == null || isSending) return;
    final code = codeController.text.trim().toUpperCase();
    if (!RegExp(r'^[A-Z2-7]{10}$').hasMatch(code)) {
      setState(() => status = 'Enter the 10-character code from the door.');
      return;
    }

    setState(() {
      isSending = true;
      status = null;
    });
    try {
      final response = await postPairing('/confirm', {
        'device_id': deviceId!,
        'code': code,
      });
      if (!mounted) return;
      if (response.statusCode == 200) {
        await storage.write(key: 'pairing_shared_key', value: code);
        if (!mounted) return;
        codeController.clear();
        setState(() {
          isSynced = true;
          isEnteringCode = false;
          status = 'Synced.';
        });
        return;
      }
      setState(() {
        status = response.statusCode == 400
            ? 'Invalid or expired code.'
            : 'Confirmation failed (${response.statusCode}).';
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => status = 'Could not confirm or save the code.');
    } finally {
      if (mounted) setState(() => isSending = false);
    }
  }

  // Void the pending key on the backend and return to the Sync button.
  Future<void> cancel() async {
    if (deviceId == null || isSending) return;
    setState(() {
      isSending = true;
      status = null;
    });
    try {
      final response = await postPairing('/cancel', {'device_id': deviceId!});
      if (!mounted) return;
      if (response.statusCode == 200 || response.statusCode == 409) {
        codeController.clear();
        setState(() {
          isEnteringCode = false;
          status = response.statusCode == 200
              ? 'Pairing cancelled.'
              : 'No pending pairing to cancel.';
        });
        return;
      }
      setState(() => status = 'Cancel failed (${response.statusCode}).');
    } catch (_) {
      if (!mounted) return;
      setState(() => status = 'Could not cancel pairing. Try again.');
    } finally {
      if (mounted) setState(() => isSending = false);
    }
  }

  // Remove the confirmed pairing from backend and secure storage.
  Future<void> resetSync() async {
    if (deviceId == null || isSending) return;
    setState(() {
      isSending = true;
      status = null;
    });
    try {
      final key = await storage.read(key: 'pairing_shared_key');
      if (key == null) {
        if (mounted) setState(() => status = 'Saved key not found.');
        return;
      }
      final response = await postPairing('/unpair', {
        'device_id': deviceId!,
        'code': key,
      });
      if (!mounted) return;
      if (response.statusCode != 200) {
        setState(() => status = 'Reset failed (${response.statusCode}).');
        return;
      }
      await storage.delete(key: 'pairing_shared_key');
      if (!mounted) return;
      setState(() {
        isSynced = false;
        status = 'Sync reset. Press Sync for a new code.';
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => status = 'Could not reset sync. Try again.');
    } finally {
      if (mounted) setState(() => isSending = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    return Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (!isReady && status == null) const CircularProgressIndicator(),
          if (isReady && isSynced) const Text('Synced'),
          if (isReady && isSynced)
            TextButton(
              onPressed: isSending ? null : resetSync,
              child: Text(isSending ? 'Resetting…' : 'Reset sync'),
            ),
          if (isReady && !isSynced && !isEnteringCode)
            ElevatedButton(
              onPressed: isSending ? null : sync,
              child: Text(isSending ? 'Sending…' : 'Sync'),
            ),
          if (isEnteringCode && !isSynced) ...[
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 32),
              child: TextField(
                controller: codeController,
                textCapitalization: TextCapitalization.characters,
                maxLength: 10,
                decoration: const InputDecoration(labelText: 'Code on door'),
                onSubmitted: (_) => confirm(),
              ),
            ),
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                ElevatedButton(
                  onPressed: isSending ? null : confirm,
                  child: Text(isSending ? 'Checking…' : 'Confirm'),
                ),
                const SizedBox(width: 12),
                TextButton(
                  onPressed: isSending ? null : cancel,
                  child: const Text('Cancel'),
                ),
              ],
            ),
          ],
          if (status != null) ...[
            const SizedBox(height: 12),
            Text(status!, textAlign: TextAlign.center),
          ],
        ],
      ),
    );
  }
}
