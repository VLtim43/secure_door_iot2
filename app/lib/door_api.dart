import 'dart:convert';
import 'dart:math';
import 'dart:typed_data';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:http/http.dart' as http;
import 'package:pointycastle/asn1.dart';
import 'package:pointycastle/export.dart';

typedef AccessEntry = ({
  DateTime startedAt,
  String result,
  String? reason,
  DateTime? openingCommandedAt,
});

class DoorApi {
  static const storage = FlutterSecureStorage();
  static const _doorIdKey = 'paired_door_id';
  static const _privateKey = 'door_owner_private_key';
  static const _url = String.fromEnvironment('PAIRING_URL');
  static final _curve = ECDomainParameters('prime256v1');

  // Unlock the paired screens only when this app has the door's private key.
  static Future<String?> pairedDoor() async {
    if (await storage.read(key: _privateKey) == null) return null;
    return storage.read(key: _doorIdKey);
  }

  // Delete cloud ownership; a false return means the door missed its reset notice.
  static Future<bool> deletePairing(String doorId) async {
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    final result = await _post('/sync/delete', {
      'issued_at': issuedAt,
      'signature': await _sign('sync/delete\n$doorId\n$issuedAt'),
    }, expectedStatus: 200);
    return result['door_notified'] == true;
  }

  // Remove phone's owner key, paired door ID and offline TOTP secret.
  static Future<void> forgetPairing(String doorId) async {
    await storage.delete(key: 'totp_secret_$doorId');
    await storage.delete(key: _doorIdKey);
    await storage.delete(key: _privateKey);
  }

  // Keep the key before sending it so a retry uses the same owner identity.
  static Future<String> pair(String code) async {
    final savedKey = await storage.read(key: _privateKey);
    final BigInt privateKey;
    if (savedKey == null) {
      final random = Random.secure();
      final seed = Uint8List.fromList(
        List.generate(32, (_) => random.nextInt(256)),
      );
      final generator = ECKeyGenerator()
        ..init(
          ParametersWithRandom(
            ECKeyGeneratorParameters(_curve),
            FortunaRandom()..seed(KeyParameter(seed)),
          ),
        );
      privateKey = generator.generateKeyPair().privateKey.d!;
      await storage.write(
        key: _privateKey,
        value: privateKey.toRadixString(16),
      );
    } else {
      privateKey = BigInt.parse(savedKey, radix: 16);
    }

    // Encode the P-256 public point as the backend's SPKI DER public key.
    final algorithm = ASN1Sequence(
      elements: [
        ASN1ObjectIdentifier.fromIdentifierString('1.2.840.10045.2.1'),
        ASN1ObjectIdentifier.fromIdentifierString('1.2.840.10045.3.1.7'),
      ],
    );
    final publicKey = ASN1Sequence(
      elements: [
        algorithm,
        ASN1BitString(stringValues: (_curve.G * privateKey)!.getEncoded(false)),
      ],
    );
    final result = await _post('/sync/accept', {
      'code': code,
      'public_key': base64Encode(publicKey.encode()),
    }, expectedStatus: 200);
    final doorId = result['door_id'];
    if (result['status'] != 'accepted' || doorId is! String || doorId.isEmpty) {
      throw const FormatException('Unexpected pairing response.');
    }
    await storage.write(key: _doorIdKey, value: doorId);
    return doorId;
  }

  // Sign the setup request with the same key registered during pairing.
  static Future<void> requestTotp(String doorId) async {
    final issuedAt = DateTime.now().millisecondsSinceEpoch ~/ 1000;
    await _post('/totp/setup', {
      'issued_at': issuedAt,
      'signature': await _sign('totp/setup\n$doorId\n$issuedAt'),
    }, expectedStatus: 202);
  }

  // Tell the door to replace its setup QR with the first-code prompt.
  static Future<void> totpReady(String doorId) async {
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    await _post('/totp/ready', {
      'issued_at': issuedAt,
      'signature': await _sign('totp/ready\n$doorId\n$issuedAt'),
    }, expectedStatus: 200);
  }

  // Check whether the door has confirmed its first code.
  static Future<bool> totpStatus(String doorId) async {
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    final result = await _post('/totp/status', {
      'issued_at': issuedAt,
      'signature': await _sign('totp/status\n$doorId\n$issuedAt'),
    }, expectedStatus: 200);
    return result['confirmed'] == true;
  }

  // Load or save the ordered access methods using the paired owner's key.
  static Future<List<String>> accessMethods(
    String doorId, {
    List<String>? methods,
  }) async {
    final path = methods == null
        ? '/access/settings/read'
        : '/access/settings/save';
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    final message = '$path\n$doorId\n$issuedAt';
    final signature = await _sign(
      methods == null ? message : '$message\n${methods.join(',')}',
    );
    final result = await _post(path, {
      'issued_at': issuedAt,
      'signature': signature,
      'methods': ?methods,
    }, expectedStatus: 200);
    final saved = result['methods'];
    if (saved is! List || saved.isEmpty || saved.first != 'rfid') {
      throw const FormatException('Unexpected access settings.');
    }
    return List<String>.from(saved);
  }

  // Fetch the latest access attempts using the paired owner's key.
  static Future<List<AccessEntry>> accessActivity(String doorId) async {
    const path = '/access/activity';
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    final response = await _post(path, {
      'issued_at': issuedAt,
      'signature': await _sign('$path\n$doorId\n$issuedAt'),
    }, expectedStatus: 200);
    final entries = response['entries'] as List<dynamic>;
    return [
      for (final entry in entries)
        (
          startedAt: DateTime.fromMillisecondsSinceEpoch(
            (entry['started_at'] as int) * 1000,
          ),
          result: entry['result'] as String,
          reason: entry['reason'] as String?,
          openingCommandedAt: entry['opening_commanded_at'] is int
              ? DateTime.fromMillisecondsSinceEpoch(
                  (entry['opening_commanded_at'] as int) * 1000,
                )
              : null,
        ),
    ];
  }

  // Sign the exact request message with the paired private key.
  static Future<String> _sign(String message) async {
    final savedKey = await storage.read(key: _privateKey);
    if (savedKey == null) {
      throw StateError('Pair this app with the door first.');
    }
    final privateKey = ECPrivateKey(BigInt.parse(savedKey, radix: 16), _curve);
    final signer = Signer('SHA-256/DET-ECDSA')
      ..init(true, PrivateKeyParameter(privateKey));
    final signature = signer.generateSignature(
      Uint8List.fromList(utf8.encode(message)),
    ) as ECSignature;
    final der = ASN1Sequence(
      elements: [ASN1Integer(signature.r), ASN1Integer(signature.s)],
    );
    return base64Encode(der.encode());
  }

  // Confirm enrollment with the first code generated from the setup secret.
  static Future<void> confirmTotp(String code) async {
    final result = await _post('/totp/confirm', {
      'code': code,
    }, expectedStatus: 200);
    if (result['valid'] != true) {
      throw StateError('Code did not match. Check the secret and try again.');
    }
  }

  // Revoke the server secret and reset the door to RFID-only access.
  static Future<void> revokeTotp(String doorId) async {
    final issuedAt = DateTime.now().millisecondsSinceEpoch;
    await _post('/totp/revoke', {
      'issued_at': issuedAt,
      'signature': await _sign('totp/revoke\n$doorId\n$issuedAt'),
    }, expectedStatus: 200);
  }

  // Send JSON to the configured Function URL and surface backend errors.
  static Future<Map<String, dynamic>> _post(
    String path,
    Map<String, Object> body, {
    required int expectedStatus,
  }) async {
    if (_url.isEmpty) {
      throw StateError('Set PAIRING_URL in app/.env and run with --dart-define-from-file=.env.');
    }
    final response = await http
        .post(
          Uri.parse(_url).resolve(path),
          headers: {'Content-Type': 'application/json'},
          body: jsonEncode(body),
        )
        .timeout(const Duration(seconds: 15));
    final decoded = jsonDecode(response.body);
    if (response.statusCode != expectedStatus) {
      final error = decoded is Map ? decoded['error'] : null;
      throw StateError(
        error is String ? error : 'Request failed (${response.statusCode}).',
      );
    }
    if (decoded is! Map<String, dynamic>) {
      throw const FormatException('Unexpected door response.');
    }
    return decoded;
  }
}
