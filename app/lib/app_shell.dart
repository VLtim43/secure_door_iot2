import 'package:flutter/material.dart';

import 'door_api.dart';
import 'debug_demo.dart';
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
  int selectedIndex = 0;
  bool loading = true;
  String? pairedDoorId;
  String? loadError;

  @override
  void initState() {
    super.initState();
    loadPairedDoor();
  }

  // Restore the local pairing before showing the TOTP tab.
  Future<void> loadPairedDoor() async {
    if (DebugDemo.enabled) {
      setState(() => loading = false);
      return;
    }
    try {
      final doorId = await DoorApi.pairedDoor();
      if (!mounted) return;
      setState(() {
        pairedDoorId = doorId;
        loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        loadError = 'Could not load paired door.';
        loading = false;
      });
    }
  }

  // Switch navigation after the backend confirms pairing and the app saves it.
  void markDoorPaired(String doorId) {
    setState(() {
      pairedDoorId = doorId;
      selectedIndex = 0;
    });
  }

  @override
  Widget build(BuildContext context) {
    final doorId = pairedDoorId;
    final paired = doorId != null && doorId.isNotEmpty;
    final pages = paired
        ? <Widget>[
            TotpPage(doorId: doorId),
            if (selectedIndex == 1)
              ActivityPage(key: ValueKey(doorId), doorId: doorId)
            else
              const SizedBox.shrink(),
            SettingsPage(key: ValueKey(doorId), doorId: doorId),
          ]
        : <Widget>[
            PairDevicePage(onPaired: markDoorPaired),
            const SettingsPage(),
          ];

    return Scaffold(
      appBar: AppBar(
        title: const Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(Icons.shield_outlined),
            SizedBox(width: 12),
            Text('Secure Door'),
          ],
        ),
        actions: DebugDemo.enabled
            ? [
                if (paired)
                  TextButton(
                    onPressed: () {
                      DebugDemo.reset();
                      setState(() {
                        pairedDoorId = null;
                        selectedIndex = 0;
                      });
                    },
                    child: const Text('Restart demo'),
                  )
                else
                  const Center(
                    child: Padding(
                      padding: EdgeInsets.only(right: 16),
                      child: Text('DEMO'),
                    ),
                  ),
              ]
            : null,
      ),
      body: loadError != null
          ? Center(child: Text(loadError!))
          : loading
          ? const Center(child: CircularProgressIndicator())
          : IndexedStack(index: selectedIndex, children: pages),
      bottomNavigationBar: loading || loadError != null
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
                        icon: Icon(Icons.password_outlined),
                        selectedIcon: Icon(Icons.password),
                        label: 'TOTP',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.history_outlined),
                        selectedIcon: Icon(Icons.history),
                        label: 'Activity',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.settings_outlined),
                        selectedIcon: Icon(Icons.settings),
                        label: 'Settings',
                      ),
                    ]
                  : const [
                      NavigationDestination(
                        icon: Icon(Icons.link_outlined),
                        selectedIcon: Icon(Icons.link),
                        label: 'Pair Device',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.settings_outlined),
                        selectedIcon: Icon(Icons.settings),
                        label: 'Settings',
                      ),
                    ],
            ),
    );
  }
}
