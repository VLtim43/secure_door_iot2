# app

Pair the door by entering the setup code shown on its OLED. Then open **TOTP** and
tap **Request TOTP**. Scan the door's QR on Android, or enter the secret manually
after pressing IR Left. Linux uses manual entry.

Run `flutter run` from this directory. Pass `--dart-define=PAIRING_URL=<function-url>`
to use a different backend.

In debug mode (`flutter run -d linux`), the app uses an in-memory demo instead of
the backend. The sample pairing code and TOTP secret are filled in; tap **Pair
device**, then **Request TOTP** and **Save secret** to preview the code screen.
Settings can be changed without a door. **Restart demo** returns to pairing.
Demo values are not real door credentials and reset when the app restarts.
Release mode (`flutter run -d linux --release`) uses the real backend.

## Getting Started

This project is a starting point for a Flutter application.

A few resources to get you started if this is your first Flutter project:

- [Learn Flutter](https://docs.flutter.dev/get-started/learn-flutter)
- [Write your first Flutter app](https://docs.flutter.dev/get-started/codelab)
- [Flutter learning resources](https://docs.flutter.dev/reference/learning-resources)

For help getting started with Flutter development, view the
[online documentation](https://docs.flutter.dev/), which offers tutorials,
samples, guidance on mobile development, and a full API reference.
