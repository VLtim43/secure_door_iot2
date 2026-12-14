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
              (
                startedAt: now.subtract(const Duration(minutes: 24)),
                result: 'deny',
                reason: 'invalid_code',
                openingCommandedAt: null,
              ),
              (
                startedAt: now.subtract(const Duration(hours: 2)),
                result: 'grant',
                reason: null,
                openingCommandedAt: now.subtract(const Duration(hours: 2)),
              ),
              (
                startedAt: now.subtract(const Duration(hours: 5)),
                result: 'deny',
                reason: 'cancelled',
                openingCommandedAt: null,
              ),
              (
                startedAt: now.subtract(const Duration(days: 1)),
                result: 'deny',
                reason: 'method_not_configured',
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

  // Keep every attempt in one compact, fixed-height table row.
  Widget _activityRow(
    BuildContext context,
    MaterialLocalizations labels,
    AccessEntry entry,
  ) {
    final status = switch ((entry.result, entry.reason)) {
      ('grant', _) => 'Granted',
      ('deny', 'timeout') => 'Timed out',
      ('deny', 'cancelled') => 'Canceled',
      ('deny', _) => 'Denied',
      ('next', _) => 'In progress',
      _ => 'Unknown',
    };
    final detail = switch ((
      entry.result,
      entry.reason,
      entry.openingCommandedAt,
    )) {
      ('grant', _, final DateTime opened) =>
        'Servo commanded open at ${labels.formatTimeOfDay(TimeOfDay.fromDateTime(opened))}',
      ('grant', _, null) => 'Servo opening not reported',
      (_, 'card_denied', _) => 'Card not allowed',
      (_, 'invalid_code', _) => 'Incorrect code',
      (_, 'method_not_configured', _) => 'Method not configured',
      (_, 'unsupported_policy', _) => 'Unsupported access policy',
      (_, 'timeout', _) => 'Access attempt expired',
      (_, 'cancelled', _) => 'Access attempt canceled',
      _ => 'Access attempt',
    };
    final (background, foreground) = switch (entry.result) {
      'grant' => (const Color(0xFFDCF5E6), const Color(0xFF146C3B)),
      'deny' => (const Color(0xFFFFE6E6), const Color(0xFFB4232D)),
      _ => (const Color(0xFFDDEFFF), const Color(0xFF075B9B)),
    };

    return SizedBox(
      height: 68,
      child: Row(
        children: [
          Expanded(
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Container(
                  width: 96,
                  padding: const EdgeInsets.symmetric(
                    horizontal: 9,
                    vertical: 3,
                  ),
                  decoration: BoxDecoration(
                    color: background,
                    borderRadius: BorderRadius.circular(8),
                  ),
                  child: Text(
                    status,
                    textAlign: TextAlign.center,
                    style: Theme.of(context).textTheme.labelSmall?.copyWith(
                      color: foreground,
                      fontWeight: FontWeight.w700,
                    ),
                  ),
                ),
                const SizedBox(height: 2),
                Text(
                  detail,
                  maxLines: 2,
                  overflow: TextOverflow.ellipsis,
                  style: Theme.of(context).textTheme.bodySmall,
                ),
              ],
            ),
          ),
          const SizedBox(width: 12),
          SizedBox(
            width: 100,
            child: Text(
              '${labels.formatShortDate(entry.startedAt)}\n'
              '${labels.formatTimeOfDay(TimeOfDay.fromDateTime(entry.startedAt))}',
              textAlign: TextAlign.end,
              style: Theme.of(context).textTheme.labelSmall,
            ),
          ),
        ],
      ),
    );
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
          Row(
            children: [
              Icon(
                Icons.door_front_door_outlined,
                size: 28,
                color: Theme.of(context).colorScheme.primary,
              ),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      'Paired door',
                      style: Theme.of(context).textTheme.bodySmall,
                    ),
                    Text(
                      widget.doorId,
                      overflow: TextOverflow.ellipsis,
                      style: Theme.of(context).textTheme.titleMedium
                          ?.copyWith(fontWeight: FontWeight.w600),
                    ),
                  ],
                ),
              ),
            ],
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
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 24),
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
          if (_entries.isNotEmpty) ...[
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 10),
              child: Row(
                children: [
                  Expanded(
                    child: Text(
                      'RESULT',
                      style: Theme.of(context).textTheme.labelSmall,
                    ),
                  ),
                  SizedBox(
                    width: 100,
                    child: Text(
                      'DATE & TIME',
                      textAlign: TextAlign.end,
                      style: Theme.of(context).textTheme.labelSmall,
                    ),
                  ),
                ],
              ),
            ),
            const Divider(height: 1),
          ],
          for (final entry in _entries) ...[
            _activityRow(context, labels, entry),
            const Divider(height: 1),
          ],
        ],
      ),
    );
  }
}
