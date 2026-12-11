# Flutter app

| Mode | Command |
| --- | --- |
| Local demo | `flutter run` |
| Live backend | `flutter run --release` |
| Live backend override | `flutter run --release --dart-define=PAIRING_URL=<function-url>` |

Run from `app/`. Add `-d linux` for the Linux desktop app.

- **Pair Device:** enter the code shown on the OLED.
- **TOTP:** request enrollment, then scan the QR on Android or enter the secret
  manually. Enter the first rotating code on the door's IR remote.
- **Activity:** view access attempts and servo command timestamps.
- **Settings:** change access policy or delete pairing.
- **Restart demo:** reset in-memory demo data.
