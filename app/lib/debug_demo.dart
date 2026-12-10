import 'package:flutter/foundation.dart';

// Keep preview data in memory so debug builds never use real door credentials.
class DebugDemo {
  static const enabled = kDebugMode;
  static const doorId = 'demo-door';
  static const pairingCode = 'ABCD2345';
  static const sampleSecret = 'JBSWY3DP';

  static String? secret;
  static bool totp = false;
  static bool pin = false;

  static void reset() {
    secret = null;
    totp = false;
    pin = false;
  }
}
