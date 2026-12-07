import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';

import 'pages/activity/activity.dart';
import 'pages/home/totp.dart';
import 'pages/pair_device/pair_device.dart';
import 'pages/settings/settings.dart';

class AppShell extends StatefulWidget {
  const AppShell({super.key});

  @override
  State<AppShell> createState() => _AppShellState();
}

class _AppShellState extends State<AppShell> {
  static const storage = FlutterSecureStorage();
  static const doorIdKey = 'paired_door_id';

  int selectedIndex = 0;
  bool? hasPairedDoor;
  String? loadError;

  @override
  void initState() {
    super.initState();
    loadPairedDoor();
  }

  // Keep device pairing separate from the later TOTP shared key.
  Future<void> loadPairedDoor() async {
    try {
      final doorId = await storage.read(key: doorIdKey);
      if (!mounted) return;
      setState(() {
        hasPairedDoor = doorId != null && doorId.isNotEmpty;
        selectedIndex = 0;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => loadError = 'Could not load paired door.');
    }
  }

  // Door claiming will call this only after the backend confirms the door.
  Future<void> markDoorPaired(String doorId) async {
    await storage.write(key: doorIdKey, value: doorId);
    if (!mounted) return;
    setState(() {
      hasPairedDoor = true;
      selectedIndex = 0;
    });
  }

  @override
  Widget build(BuildContext context) {
    final paired = hasPairedDoor ?? false;
    final pages = paired
        ? const <Widget>[TOTPpage(), ActivityPage(), SettingsPage()]
        : <Widget>[
            PairDevicePage(onPaired: markDoorPaired),
            const SettingsPage(),
          ];

    return Scaffold(
      appBar: AppBar(
        backgroundColor: Colors.cyan,
        title: const Text('Secure Door'),
      ),
      body: loadError != null
          ? Center(child: Text(loadError!))
          : hasPairedDoor == null
          ? const Center(child: CircularProgressIndicator())
          : IndexedStack(index: selectedIndex, children: pages),
      bottomNavigationBar: hasPairedDoor == null || loadError != null
          ? null
          : NavigationBar(
              selectedIndex: selectedIndex,
              onDestinationSelected: (index) {
                setState(() {
                  selectedIndex = index;
                });
              },
              destinations: paired
                  ? const [
                      NavigationDestination(
                        icon: Icon(Icons.password),
                        label: 'TOTP',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.history),
                        label: 'Activity',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.settings),
                        label: 'Settings',
                      ),
                    ]
                  : const [
                      NavigationDestination(
                        icon: Icon(Icons.bluetooth),
                        label: 'Pair Device',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.settings),
                        label: 'Settings',
                      ),
                    ],
            ),
    );
  }
}
