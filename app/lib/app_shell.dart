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
  bool deletingPairing = false;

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

  // Require confirmation before deleting cloud ownership and phone credentials.
  Future<void> deletePairing() async {
    final doorId = pairedDoorId;
    if (doorId == null || deletingPairing) return;
    final choice = await showDialog<String>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Delete pairing?'),
        content: const Text(
          'Delete owner, TOTP and access settings. Saved RFID cards stay. '
          'The door must be online to receive the reset.',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context),
            child: const Text('Cancel'),
          ),
          TextButton(
            onPressed: () => Navigator.pop(context, 'local'),
            child: const Text('Forget phone only'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(context, 'delete'),
            child: const Text('Delete pairing'),
          ),
        ],
      ),
    );
    if (choice == null || !mounted) return;
    setState(() => deletingPairing = true);
    String? notice;
    try {
      if (DebugDemo.enabled) {
        DebugDemo.reset();
      } else {
        if (choice == 'delete') {
          try {
            final notified = await DoorApi.deletePairing(doorId);
            if (!notified) {
              notice = 'Cloud deleted. Reset door locally if it stays paired.';
            }
          } on StateError catch (error) {
            if (error.message != 'door not synced' &&
                error.message != 'door owner changed') {
              rethrow;
            }
            notice = 'Cloud pairing already gone. Reset door locally if it stays paired.';
          }
        } else {
          notice = 'Phone forgotten. Cloud and door were not reset.';
        }
        await DoorApi.forgetPairing(doorId);
      }
      if (!mounted) return;
      setState(() {
        pairedDoorId = null;
        selectedIndex = 0;
      });
      if (notice != null) {
        ScaffoldMessenger.of(context)
            .showSnackBar(SnackBar(content: Text(notice)));
      }
    } catch (_) {
      if (mounted) {
        ScaffoldMessenger.of(context).showSnackBar(
          const SnackBar(
            content: Text(
              'Could not delete pairing. Try again or forget phone only.',
            ),
          ),
        );
      }
    } finally {
      if (mounted) setState(() => deletingPairing = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final doorId = pairedDoorId;
    final paired = doorId != null && doorId.isNotEmpty;
    final pages = paired
        ? <Widget>[
            if (selectedIndex == 0)
              ActivityPage(key: ValueKey(doorId), doorId: doorId)
            else
              const SizedBox.shrink(),
            TotpPage(doorId: doorId),
            SettingsPage(
              key: ValueKey(doorId),
              doorId: doorId,
              onDeletePairing: deletingPairing ? null : deletePairing,
            ),
          ]
        : <Widget>[
            PairDevicePage(onPaired: markDoorPaired),
            const SettingsPage(),
          ];

    return Scaffold(
      appBar: AppBar(
        title: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Container(
              padding: const EdgeInsets.all(8),
              decoration: BoxDecoration(
                color: Theme.of(context).colorScheme.primary,
                borderRadius: BorderRadius.circular(12),
              ),
              child: const Icon(
                Icons.door_front_door_rounded,
                color: Colors.white,
                size: 20,
              ),
            ),
            SizedBox(width: 12),
            Text('Secure Door', style: TextStyle(fontWeight: FontWeight.w700)),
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
                        icon: Icon(Icons.space_dashboard_outlined),
                        selectedIcon: Icon(Icons.space_dashboard_rounded),
                        label: 'Overview',
                      ),
                      NavigationDestination(
                        icon: Icon(Icons.password_outlined),
                        selectedIcon: Icon(Icons.password),
                        label: 'Codes',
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
                        label: 'Pair',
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
