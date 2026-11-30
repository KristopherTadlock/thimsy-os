import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:thimsy_installer/engine/events.dart';

Future<List<EngineEvent>> decode(List<String> chunks) =>
    Stream.fromIterable(chunks).transform(const JsonLinesDecoder()).toList();

void main() {
  group('JsonLinesDecoder', () {
    test('joins a line split across chunks', () async {
      final events = await decode([
        '{"type":"stage","stage":"fetch","ti',
        'tle":"Downloading"}\n',
      ]);
      expect(events, hasLength(1));
      final e = events.single as StageEvent;
      expect(e.stage, 'fetch');
      expect(e.title, 'Downloading');
    });

    test('splits several events in one chunk', () async {
      final events = await decode([
        '{"type":"log","level":"info","message":"a"}\n'
            '{"type":"progress","stage":"fetch","label":"x","done":5,"total":10}\n'
            '{"type":"result","ok":true,"job":"/w/jobs/j"}',
      ]);
      expect(events.map((e) => e.runtimeType).toList(), [
        LogEvent,
        ProgressEvent,
        ResultEvent,
      ]);
      expect((events[1] as ProgressEvent).fraction, 0.5);
      expect((events[2] as ResultEvent).str('job'), '/w/jobs/j');
    });

    test('turns a malformed line into a log event', () async {
      final events = await decode(['not json at all\n', '[1,2]\n', '\n']);
      expect(events, hasLength(2));
      expect(events.every((e) => e is LogEvent), isTrue);
      expect((events.first as LogEvent).message, 'not json at all');
    });

    test('handles CRLF line endings', () async {
      final events = await decode(['{"type":"log","message":"w"}\r\n']);
      expect((events.single as LogEvent).message, 'w');
    });

    test('unknown event types become debug logs', () async {
      final events = await decode(['{"type":"future_thing","x":1}\n']);
      expect((events.single as LogEvent).level, 'debug');
    });
  });

  group('models', () {
    test('parses a catalog with host support and host_message', () {
      final e = EngineEvent.fromJson({
        'type': 'catalog',
        'version': '0.1.0',
        'host': 'macos',
        'devices': [
          {
            'id': 'anbernic-rg557',
            'name': 'Anbernic RG557',
            'maker': 'Anbernic',
            'soc': 'MediaTek Dimensity 8300',
            'display': '1920×1080',
            'status': 'testing',
            'support': {
              'build': 'verified',
              'boot': 'none',
              'install': {'windows': 'automated', 'macos': 'none'},
            },
            'host_message': 'Use Windows for this one.',
          },
          {
            'id': 'x',
            'name': 'X',
            'support': {
              'install': {'macos': 'untested'},
            },
          },
        ],
        'profiles': [
          {'id': 'medium', 'name': 'Medium', 'summary': 's', 'available': true},
        ],
      });
      final cat = (e as CatalogEvent).catalog;
      expect(cat.host, 'macos');
      final rg = cat.devices.first;
      expect(rg.installableOn('macos'), isFalse);
      expect(rg.installableOn('windows'), isTrue);
      expect(rg.buildVerified, isTrue);
      expect(rg.needsWindowsMessage, 'Use Windows for this one.');
      final x = cat.devices.last;
      expect(x.installableOn('macos'), isTrue);
      expect(x.worksOn('macos'), isFalse);
      expect(x.needsWindowsMessage, DeviceInfo.defaultHostMessage);
      expect(cat.profiles.single.available, isTrue);
    });

    test('parses a plan with guides', () {
      final e = EngineEvent.fromJson({
        'type': 'plan',
        'device': 'd',
        'profile': 'medium',
        'available': true,
        'emulators': [
          {'id': 'ppsspp', 'name': 'PPSSPP', 'systems': 'PSP'},
        ],
        'excluded': [
          {'id': 'armsx2', 'name': 'ARMSX2', 'reason': 'needs ARMv8.2'},
        ],
        'download_bytes': 10,
        'disk_bytes': 20,
        'partitions': ['super'],
        'wipes_data': false,
        'guides': {
          'backup': [
            {'title': 't', 'body': 'b'},
          ],
          'unlock': {
            'route': 'automated',
            'steps': [
              {'title': 'u', 'body': 'v', 'link': 'https://x'},
            ],
          },
        },
      });
      final plan = (e as PlanEvent).plan;
      expect(plan.emulators.single.detail, 'PSP');
      expect(plan.excluded.single.reason, 'needs ARMv8.2');
      expect(plan.wipesData, isFalse);
      expect(plan.guides.unlockRoute, 'automated');
      expect(plan.guides.unlock.single.link, 'https://x');
      expect(plan.guides.firstBoot, isEmpty);
    });
  });

  group('Linux card lines', () {
    test('linux_catalog: products, variants and the device they pick', () {
      final e = EngineEvent.fromJson({
        'type': 'linux_catalog',
        'release': '0.1.0-alpha1',
        'manifest_version': 1,
        'source': 'bundled',
        'products': [
          {
            'id': 'anbernic-rg-arc-d',
            'name': 'Anbernic RG ARC-D',
            'maker': 'Anbernic',
            'family': 'rk3566',
            'soc': 'Rockchip RK3566',
            'questions': [],
            'devices': [
              {
                'id': 'anbernic-rg-arc-d',
                'answers': {},
                'status': 'imported',
                'level': 'built',
                'installable': true,
                'reason': null,
                'min_bytes': 7000000000,
                'download_bytes': 655827200,
              },
            ],
          },
          {
            'id': 'p',
            'name': 'P',
            'questions': [
              {
                'id': 'memory',
                'text': 'Which memory?',
                'answers': [
                  {
                    'value': 'ddr4',
                    'text': 'DDR4',
                    'how_to_tell': 'The label says DDR4.',
                    'picture': {'url': 'https://x/ddr4.png', 'sha256': 'ab'},
                  },
                  {'value': 'ddr3', 'text': 'DDR3'},
                ],
              },
            ],
            'devices': [
              {
                'id': 'p-ddr4',
                'answers': {'memory': 'ddr4'},
                'level': 'works',
                'installable': true,
              },
              {
                'id': 'p-ddr3',
                'answers': {'memory': 'ddr3'},
                'installable': false,
                'reason': 'Not ready yet',
              },
            ],
          },
        ],
      });
      final cat = (e as LinuxCatalogEvent).catalog;
      expect(cat.release, '0.1.0-alpha1');
      expect(cat.manifestVersion, 1);
      expect(cat.source, 'bundled');
      final arc = cat.products.first;
      expect(arc.installable, isTrue);
      expect(arc.deviceFor(const {})?.id, 'anbernic-rg-arc-d');
      expect(arc.deviceFor(const {})?.untested, isTrue);
      expect(arc.deviceFor(const {})?.minBytes, 7000000000);
      final p = cat.products.last;
      final ddr4 = p.questions.single.answers.first;
      expect(ddr4.howToTell, 'The label says DDR4.');
      expect(ddr4.pictureUrl, 'https://x/ddr4.png');
      expect(ddr4.picturePath, isNull);
      expect(p.questions.single.answers.last.howToTell, isNull);
      expect(p.answeredAll(const {}), isFalse);
      expect(p.deviceFor(const {}), isNull);
      expect(p.deviceFor(const {'memory': 'ddr4'})?.id, 'p-ddr4');
      expect(p.deviceFor(const {'memory': 'ddr4'})?.untested, isFalse);
      final ddr3 = p.deviceFor(const {'memory': 'ddr3'});
      expect(ddr3?.installable, isFalse);
      expect(ddr3?.reason, 'Not ready yet');
      expect(p.deviceFor(const {'memory': 'ddr5'}), isNull);
    });

    test('drives: kind, reader, library, confirm, refused and the '
        'fingerprint', () {
      final e = EngineEvent.fromJson({
        'type': 'drives',
        'drives': [
          {
            'id': 'd1',
            'path': r'\\.\PhysicalDrive3',
            'kind': 'sd',
            'reader': 'usb_id',
            'bus': 'usb',
            'vendor': 'Generic',
            'model': 'STORAGE DEVICE',
            'serial': 's1',
            'usb_id': '05e3:0751',
            'slot': r'USBSTOR\DISK&VEN_GENERIC\1&0',
            'lun': 0,
            'media': true,
            'probe': 'ok',
            'problem': null,
            'bytes': 31914983424,
            'sector_bytes': 512,
            'read_only': false,
            'labels': ['NO NAME'],
            'filesystems': ['fat32'],
            'mounted': ['E:'],
            'partitions': [
              {'offset': 4194304, 'bytes': 31910789120},
            ],
            'library': {
              'offset': 2799697920,
              'bytes': 29400000000,
              'label': 'THIMSY',
            },
            'confirm': 'plain',
            'confirm_reason': null,
            'refused': null,
            'fingerprint': 'fp1',
          },
          {
            'id': 'd2',
            'path': '/dev/sde',
            'kind': 'maybe',
            'reader': null,
            'bytes': 1000204886016,
            'read_only': true,
            'library': null,
            'confirm': 'typed',
            'confirm_reason': 'unsure',
            'refused': 'read_only',
            'fingerprint': 'fp2',
          },
          {
            'id': 'd3',
            'path': '/dev/sdf',
            'kind': 'sd',
            'reader': 'multi_slot',
            'bytes': 0,
            'media': false,
            'confirm': 'plain',
            'refused': 'no_card',
            'fingerprint': 'fp3',
          },
          {
            'id': 'd4',
            'path': '/dev/sdg',
            'kind': 'maybe',
            'bytes': 0,
            'probe': 'error',
            'problem': 'The device is not ready.',
            'confirm': 'typed',
            'confirm_reason': 'unsure',
            'refused': 'not_responding',
            'fingerprint': 'fp4',
          },
          // A kind this app doesn't know: shown as unsure.
          {'id': 'd5', 'path': '/dev/sdh', 'kind': 'new', 'bytes': 5, 'fingerprint': 'fp5'},
        ],
      });
      final drives = (e as DrivesEvent).drives;
      final card = drives.first;
      expect(card.path, r'\\.\PhysicalDrive3');
      expect(card.kind, 'sd');
      expect(card.reader, 'usb_id');
      expect(card.usbId, '05e3:0751');
      expect(card.media, isTrue);
      expect(card.probe, 'ok');
      expect(card.problem, isNull);
      expect(card.unsure, isFalse);
      expect(card.empty, isFalse);
      expect(card.product, 'Generic STORAGE DEVICE');
      expect(card.labels, ['NO NAME']);
      expect(card.mounted, ['E:']);
      expect(card.library?.label, 'THIMSY');
      expect(card.library?.bytes, 29400000000);
      expect(card.typed, isFalse);
      expect(card.refused, isNull);
      expect(card.wholeGb, '32');
      final disk = drives[1];
      expect(disk.unsure, isTrue);
      expect(disk.reader, isNull);
      expect(disk.typed, isTrue);
      expect(disk.confirmReason, 'unsure');
      expect(disk.refused, 'read_only');
      expect(disk.readOnly, isTrue);
      expect(disk.library, isNull);
      expect(disk.wholeGb, '1000');
      expect(disk.product, isEmpty);
      // Left out: a card that answered.
      expect(disk.media, isTrue);
      expect(disk.probe, 'ok');
      final slot = drives[2];
      expect(slot.media, isFalse);
      expect(slot.empty, isTrue);
      expect(slot.unsure, isFalse);
      final stuck = drives[3];
      expect(stuck.probe, 'error');
      expect(stuck.problem, 'The device is not ready.');
      expect(stuck.refused, 'not_responding');
      expect(drives[4].unsure, isTrue);
    });

    test('card_plan: parts, firmware, space and guides', () {
      final e = EngineEvent.fromJson({
        'type': 'card_plan',
        'device': 'anbernic-rg-arc-d',
        'device_name': 'Anbernic RG ARC-D',
        'release': '0.1.0-alpha1',
        'installable': true,
        'level': 'built',
        'parts': [
          {
            'name': 'idbloader',
            'title': 'Boot loader',
            'bytes': 1048576,
            'download_bytes': 180224,
          },
        ],
        'image_bytes': 2660237312,
        'firmware': {
          'files': 284,
          'bytes': 43827200,
          'sources': ['linux-firmware 20260309', 'ROCKNIX 20261101'],
          'list': [
            {
              'path': 'rtw88/rtw8821c_fw.bin',
              'purpose': 'wifi',
              'source': 'linux-firmware 20260309',
              'licence': 'Redistributable',
              'bytes': 139472,
            },
          ],
        },
        'packs': [
          {'id': 'p', 'name': 'Pack', 'download_bytes': 5, 'default': true},
        ],
        'download_bytes': 655827200,
        'min_bytes': 7000000000,
        'recommended_bytes': 32000000000,
        'space': {
          'need': 10,
          'free': 5,
          'ok': false,
          'reason': 'not_enough_space',
        },
        'guides': {
          'insert': [
            {'title': 'Take the card out.', 'body': '', 'link': null},
          ],
          'boot': [
            {'title': 'Turn it on.', 'body': ''},
          ],
          'first_boot': ['The first start takes longer.'],
          'notes': [
            {'title': 'This card only starts on an ARC-D.', 'body': ''},
          ],
        },
      });
      final plan = (e as CardPlanEvent).plan;
      expect(plan.deviceName, 'Anbernic RG ARC-D');
      expect(plan.untested, isTrue);
      expect(plan.parts.single.title, 'Boot loader');
      expect(plan.parts.single.downloadBytes, 180224);
      expect(plan.firmware.files, 284);
      expect(plan.firmware.list.single.licence, 'Redistributable');
      expect(plan.packs.single.defaultOn, isTrue);
      expect(plan.space?.ok, isFalse);
      expect(plan.space?.need, 10);
      expect(plan.recommendedBytes, 32000000000);
      expect(plan.guides.steps.map((g) => g.title), [
        'Take the card out.',
        'Turn it on.',
        'The first start takes longer.',
      ]);
      expect(plan.guides.notes.single.title, startsWith('This card'));
    });

    test('card packs: default, optional, and one that does not fit', () {
      final always = CardPack.fromJson({
        'id': 'usb-adapters',
        'name': 'USB Wi-Fi and Bluetooth adapters',
        'summary': 'Firmware for USB Wi-Fi and Bluetooth adapters',
        'note': 'Always on for this device: its Wi-Fi comes from a USB adapter.',
        'default': true,
        'fits': true,
        'on': true,
        'bytes': 4864795,
      });
      expect(always.on, isTrue);
      expect(always.defaultOn, isTrue);
      expect(always.switchable, isFalse);
      expect(always.downloadBytes, 4864795);
      expect(always.note, startsWith('Always on'));
      final optional = CardPack.fromJson({
        'id': 'usb-adapters',
        'name': 'USB Wi-Fi and Bluetooth adapters',
        'note': null,
        'default': false,
        'fits': true,
        'on': false,
      });
      expect(optional.switchable, isTrue);
      expect(optional.note, isNull);
      final tooBig = CardPack.fromJson({
        'id': 'usb-adapters',
        'name': 'USB Wi-Fi and Bluetooth adapters',
        'note': "It doesn't fit on this device's card, so it can't be added.",
        'default': false,
        'fits': false,
        'on': false,
      });
      expect(tooBig.fits, isFalse);
      expect(tooBig.switchable, isFalse);
      // An engine without `fits` meant every pack fits.
      expect(CardPack.fromJson({'id': 'p', 'name': 'P'}).fits, isTrue);
    });

    test('a card plan without space or guides', () {
      final plan = CardPlan.fromJson({'device': 'd', 'installable': false});
      expect(plan.installable, isFalse);
      expect(plan.space, isNull);
      expect(plan.guides.isEmpty, isTrue);
      expect(plan.firmware.files, 0);
    });

    test('drive_after on an error and on a result', () {
      final err =
          EngineEvent.fromJson({
                'type': 'error',
                'code': 'verify_failed',
                'message': 'mismatch',
                'drive_after': {
                  'path': '/dev/sdb',
                  'serial': 's',
                  'bytes': 100,
                  'fingerprint': 'fp-after',
                },
              })
              as ErrorEvent;
      final after = err.driveAfter!;
      expect(after.fingerprint, 'fp-after');
      DriveInfo drive({
        String path = '/dev/sdb',
        int bytes = 100,
        String fingerprint = 'fp-after',
      }) => DriveInfo(
        id: 'x',
        path: path,
        kind: 'sd',
        serial: 's',
        bytes: bytes,
        fingerprint: fingerprint,
      );
      expect(after.matches(drive()), isTrue);
      expect(after.matches(drive(path: '/dev/sdc')), isFalse);
      expect(after.matches(drive(bytes: 101)), isFalse);
      expect(after.matches(drive(fingerprint: 'fp-other')), isFalse);

      final plain =
          EngineEvent.fromJson({
                'type': 'error',
                'code': 'drive_busy',
                'message': 'busy',
              })
              as ErrorEvent;
      expect(plain.driveAfter, isNull);
      final result =
          EngineEvent.fromJson({
                'type': 'result',
                'ok': true,
                'ejected': false,
                'drive_after': {'path': '/dev/sdb', 'fingerprint': 'f'},
              })
              as ResultEvent;
      expect(result.driveAfter?.fingerprint, 'f');
      final bare =
          EngineEvent.fromJson({'type': 'result', 'ok': true}) as ResultEvent;
      expect(bare.driveAfter, isNull);
    });
  });
}
