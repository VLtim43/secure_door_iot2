import 'package:flutter/material.dart';

import '../../debug_demo.dart';
import '../../door_api.dart';

class ActivityPage extends StatefulWidget {
  const ActivityPage({super.key, required this.doorId});

  final String doorId;

  @override
  State<ActivityPage> createState() => _ActivityPageState();
}

class _ActivityPageState extends State<ActivityPage> {
  List<AccessEntry> _entries = [];
  bool _loading = false;
  String? _error;

  @override
  void initState() {
    super.initState();
    _refresh();
  }

  // Reload recent attempts without removing the previous rows on failure.
  Future<void> _refresh() async {
    if (_loading) return;
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final now = DateTime.now();
      final entries = DebugDemo.enabled
          ? <AccessEntry>[
              (
                startedAt: now.subtract(const Duration(seconds: 2)),
                result: 'grant',
                reason: null,
                openingCommandedAt: now,
              ),
              (
                startedAt: now.subtract(const Duration(minutes: 4)),
                result: 'deny',
                reason: 'card_denied',
                openingCommandedAt: null,
              ),
              (
                startedAt: now.subtract(const Duration(minutes: 9)),
                result: 'deny',
                reason: 'timeout',
                openingCommandedAt: null,
              ),
            ]
          : await DoorApi.accessActivity(widget.doorId);
      if (mounted) setState(() => _entries = entries);
    } catch (_) {
      if (mounted) setState(() => _error = 'Could not load access activity.');
    } finally {
      if (mounted) setState(() => _loading = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final labels = MaterialLocalizations.of(context);
    return RefreshIndicator(
      onRefresh: _refresh,
      child: ListView(
        physics: const AlwaysScrollableScrollPhysics(),
        padding: const EdgeInsets.all(16),
        children: [
          Row(
            children: [
              Expanded(
                child: Text(
                  'Access activity',
                  style: Theme.of(context).textTheme.headlineSmall,
                ),
              ),
              IconButton(
                onPressed: _loading ? null : _refresh,
                tooltip: 'Refresh activity',
                icon: const Icon(Icons.refresh),
              ),
            ],
          ),
          if (_loading) const LinearProgressIndicator(),
          if (_error != null) Text(_error!),
          if (!_loading && _error == null && _entries.isEmpty)
            const Padding(
              padding: EdgeInsets.symmetric(vertical: 24),
              child: Text('No access attempts yet.'),
            ),
          for (final entry in _entries) ...[
            const Divider(height: 1),
            ListTile(
              contentPadding: EdgeInsets.zero,
              title: Text(switch ((entry.result, entry.reason)) {
                ('grant', _) => 'Granted',
                ('deny', 'timeout') => 'Timed out',
                ('deny', 'cancelled') => 'Canceled',
                ('deny', _) => 'Denied',
                ('next', _) => 'In progress',
                _ => 'Unknown outcome',
              }),
              subtitle: switch ((
                entry.result,
                entry.reason,
                entry.openingCommandedAt,
              )) {
                ('grant', _, final DateTime opened) => Text(
                  'Servo commanded open at ${labels.formatTimeOfDay(TimeOfDay.fromDateTime(opened))}',
                ),
                ('grant', _, null) => const Text('Servo opening not reported'),
                (_, 'card_denied', _) => const Text('Card not allowed'),
                (_, 'invalid_code', _) => const Text('Incorrect code'),
                (_, 'method_not_configured', _) => const Text(
                  'Method not configured',
                ),
                (_, 'unsupported_policy', _) => const Text(
                  'Unsupported access policy',
                ),
                _ => null,
              },
              trailing: Text(
                '${labels.formatShortDate(entry.startedAt)}\n'
                '${labels.formatTimeOfDay(TimeOfDay.fromDateTime(entry.startedAt))}',
                textAlign: TextAlign.end,
              ),
            ),
          ],
        ],
      ),
    );
  }
}
