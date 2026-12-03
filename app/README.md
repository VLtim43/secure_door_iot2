# app

Set `QR_URL` in `.env` to the full backend `/qr` URL. Then run `flutter run -d linux` from this directory.

On Sync, the ESP32 displays a QR code containing the TOTP secret. Scan it on Android/iOS, or paste its 16-character text on Linux. The app saves the secret in platform secure storage and generates six-digit SHA-1 TOTP codes every 30 seconds. The backend does not verify these codes yet.

## Getting Started

This project is a starting point for a Flutter application.

A few resources to get you started if this is your first Flutter project:

- [Learn Flutter](https://docs.flutter.dev/get-started/learn-flutter)
- [Write your first Flutter app](https://docs.flutter.dev/get-started/codelab)
- [Flutter learning resources](https://docs.flutter.dev/reference/learning-resources)

For help getting started with Flutter development, view the
[online documentation](https://docs.flutter.dev/), which offers tutorials,
samples, guidance on mobile development, and a full API reference.
