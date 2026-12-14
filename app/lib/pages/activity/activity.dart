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
        padding: const EdgeInsets.all(20),
        children: [
          Text(
            'OVERVIEW',
            style: Theme.of(context).textTheme.labelMedium?.copyWith(
              color: Theme.of(context).colorScheme.primary,
              fontWeight: FontWeight.w700,
              letterSpacing: 1.5,
            ),
          ),
          const SizedBox(height: 8),
          Row(
            children: [
              Expanded(
                child: Text(
                  'Your door',
                  style: Theme.of(context).textTheme.headlineMedium
                      ?.copyWith(fontWeight: FontWeight.w700),
                ),
              ),
              IconButton(
                onPressed: _loading ? null : _refresh,
                tooltip: 'Refresh activity',
                icon: const Icon(Icons.refresh),
              ),
            ],
          ),
          const SizedBox(height: 20),
          Card(
            color: const Color(0xFF173F49),
            child: Padding(
              padding: const EdgeInsets.all(22),
              child: Row(
                children: [
                  Container(
                    padding: const EdgeInsets.all(14),
                    decoration: BoxDecoration(
                      color: Colors.white.withValues(alpha: 0.12),
                      borderRadius: BorderRadius.circular(18),
                    ),
                    child: const Icon(
                      Icons.door_front_door_outlined,
                      color: Colors.white,
                      size: 30,
                    ),
                  ),
                  const SizedBox(width: 16),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        const Text(
                          'Paired door',
                          style: TextStyle(color: Color(0xFFB7D7D2)),
                        ),
                        const SizedBox(height: 4),
                        Text(
                          widget.doorId,
                          overflow: TextOverflow.ellipsis,
                          style: const TextStyle(
                            color: Colors.white,
                            fontSize: 18,
                            fontWeight: FontWeight.w700,
                          ),
                        ),
                      ],
                    ),
                  ),
                ],
              ),
            ),
          ),
          const SizedBox(height: 28),
          Text(
            'Recent activity',
            style: Theme.of(context).textTheme.titleLarge
                ?.copyWith(fontWeight: FontWeight.w700),
          ),
          const SizedBox(height: 12),
          if (_loading) const LinearProgressIndicator(),
          if (_error != null)
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 12),
              child: Text(
                _error!,
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              ),
            ),
          if (!_loading && _error == null && _entries.isEmpty)
            Card(
              child: Padding(
                padding: const EdgeInsets.all(24),
                child: Column(
                  children: [
                    Icon(
                      Icons.history_rounded,
                      size: 32,
                      color: Theme.of(context).colorScheme.primary,
                    ),
                    const SizedBox(height: 12),
                    const Text('No access attempts yet.'),
                    const SizedBox(height: 4),
                    const Text('Door activity will show up here.'),
                  ],
                ),
              ),
            ),
          for (final entry in _entries) ...[
            Padding(
              padding: const EdgeInsets.only(bottom: 10),
              child: Card(
                child: ListTile(
                  contentPadding: const EdgeInsets.symmetric(
                    horizontal: 16,
                    vertical: 8,
                  ),
                  leading: CircleAvatar(
                    backgroundColor: entry.result == 'grant'
                        ? const Color(0xFFD9F1EB)
                        : const Color(0xFFFCE8E4),
                    child: Icon(
                      entry.result == 'grant'
                          ? Icons.lock_open_rounded
                          : Icons.lock_outline_rounded,
                      color: entry.result == 'grant'
                          ? Theme.of(context).colorScheme.primary
                          : Theme.of(context).colorScheme.error,
                    ),
                  ),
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
                    ('grant', _, null) => const Text(
                      'Servo opening not reported',
                    ),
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
                    style: Theme.of(context).textTheme.labelSmall,
                  ),
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }
}
