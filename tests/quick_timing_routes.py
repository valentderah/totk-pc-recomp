"""Offline 1.4.3 regression tests. Pass the extracted RomFS directory as the sole argument."""
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile

import evfl

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import event_resources
import quick_reward_flows
import quick_timings as timings


def serialized(flow):
    stream = io.BytesIO()
    assert flow.write(stream)
    return stream.getvalue()


def read_flow(data):
    flow = evfl.EventFlow()
    flow.read(data)
    return flow


def verify_receipt_only(baseline, receipt):
    original = read_flow(baseline)
    copy = read_flow(receipt)
    graph = copy.flowchart
    routes = [e for e in graph.events if e.name.startswith('QuickReceiptRoute')]
    assert routes
    for route in routes:
        cases = route.data.cases
        assert set(cases) == {0, 1, 2}
        stock = cases[0].v
        assert cases[1].v is stock
        window = cases[2].v.data
        assert window.res_flowchart_name == 'GetPouchContent'
        assert window.entry_point_name in ('OpenGetWindowByActorName', 'OpenGetWindowByGameData')
        assert window.params.data['IsSuccess']
        award = window.nxt.v.data
        assert award.actor.v is stock.data.actor.v and award.actor_action.v is stock.data.actor_action.v
        assert award.params.data == stock.data.params.data
        route.name = route.name.removeprefix('QuickReceiptRoute')
        route.data = stock.data
    graph.events[:] = [e for e in graph.events if not e.name.startswith('QuickReceipt')]
    assert serialized(copy) == serialized(original)
    return len(routes)


def verify_chest_opening(baseline, prepared):
    from evfl.event import ActionEvent, ForkEvent, SubFlowEvent, SwitchEvent
    native, changed = read_flow(baseline), read_flow(prepared)

    def actions(graph, entry, facing, has_starter, category, pouch, outfit):
        starts = {ep.name: ep.main_event.v for ep in graph.entry_points}
        choices = {'EventQueryIsFaceToFace': facing, 'EventQueryExistEventStarter': 0 if has_starter else 1,
                   'EventQueryCheckPouchContentCategory': category, 'EventQueryIsPouchContent': pouch}
        choices.update(EventQueryPlayerEquipLowerArmor=outfit % 2, EventQueryIsEquipArmor=outfit // 2,
                       EventQueryWhatArchitecturalDesign=outfit % 2)
        result = []
        def visit(event):
            while event:
                data = event.data
                if isinstance(data, SwitchEvent):
                    event = data.cases[choices[data.actor_query.v.v]].v
                    continue
                if isinstance(data, ForkEvent):
                    for branch in data.forks:
                        visit(branch.v)
                    event = data.join.v
                    continue
                params = dict(data.params.data) if getattr(data, 'params', None) else {}
                if isinstance(data, SubFlowEvent):
                    if data.res_flowchart_name:
                        result.append((data.res_flowchart_name, data.entry_point_name, params))
                    else:
                        visit(starts[data.entry_point_name])
                elif isinstance(data, ActionEvent):
                    result.append((data.actor.v.identifier.name, data.actor_action.v.v, params))
                event = data.nxt.v
        visit(starts[entry])
        return result

    # Exercise both orientations and the native entry points. A held lid must never
    # gate the successful award, and must still gate every other caller of Open.
    for entry in (ep.name for ep in native.flowchart.entry_points):
        for facing in (0, 1):
            for has_starter, category, pouch in ((True, 0, 0), (True, 2, 1), (False, 0, 0)):
                for outfit in range(4):
                    args = entry, facing, has_starter, category, pouch, outfit
                    stock = actions(native.flowchart, *args)
                    mode = actions(changed.flowchart, *args)
                    if entry == 'Success' and has_starter:
                        lid, = [i for i, (_, action, params) in enumerate(stock)
                                if action == 'EventPlayAS' and params['ASName'] in ('FrontOpen', 'Open')]
                        assert stock[lid][2]['ASName'] == ('FrontOpen', 'Open')[facing]
                        assert stock[lid][2]['IsWaitEnd'] is True
                        owner, action, params = stock[lid]
                        stock[lid] = (owner, action, {**params, 'IsWaitEnd': False})
                        # The stock join has an unconditional final 30-frame hold.
                        hold, = [i for i, (_, action, params) in enumerate(stock)
                                 if action == 'EventWait' and params['Frames'] == 30]
                        del stock[hold]
                        names = [action for _, action, _ in mode]
                        for required in ('GetPouchContentWithAttachmentByActorName', 'EventTriggerTreasureBoxOpened',
                                         'EventTriggerTBoxErasePauseMask', 'EventTriggerRequestAutoSave'):
                            assert names.count(required) == 1 and names.index(required) > lid
                    assert mode == stock, args

    # Restore the one edited native edge. Every original node, actor, and parameter
    # must round-trip identically, including scripted callers not covered above.
    by_name = {e.name: e for e in changed.flowchart.events}
    origin = next(e for e in native.flowchart.events if e.name == 'Event67')
    by_name['Event67'].data.cases[0].v = by_name[origin.data.cases[0].v.name]
    changed.flowchart.events[:] = [e for e in changed.flowchart.events if not e.name.startswith('PortChest')]
    assert serialized(native) == serialized(changed)


def verify_korok_discovery(baseline, prepared):
    native, changed = read_flow(baseline), read_flow(prepared)

    def reachable(flow):
        graph = flow.flowchart
        start = next(entry.main_event.v for entry in graph.entry_points if entry.name == graph.name)
        seen, pending = {}, [start]
        while pending:
            event = pending.pop()
            if event.name in seen:
                continue
            seen[event.name] = event.data
            for name in ('nxt', 'join'):
                edge = getattr(event.data, name, None)
                if edge and edge.v:
                    pending.append(edge.v)
            pending.extend(edge.v for edge in getattr(event.data, 'cases', {}).values())
            pending.extend(edge.v for edge in getattr(event.data, 'forks', ()))
        return seen

    original, fast = reachable(native), reachable(changed)
    assert original.keys() - fast.keys() == {'Event24', 'Event35'}
    assert fast.keys() <= original.keys()
    assert original['Event35'].entry_point_name == 'Greetings'
    assert fast['Event23'].actor_action.v.v == 'EventTriggerStartBgmSimple'
    assert fast['Event51'].nxt.v.data is fast['Event10']
    assert fast['Event10'].res_flowchart_name == 'GetPouchContent'
    assert fast['Event10'].params.data['ActorName'] == 'Obj_KorokNuts'
    assert fast['Event10'].nxt.v.data is fast['Event31']
    assert fast['Event31'].entry_point_name == 'AfterGreeting'
    assert fast['Event25'].actor_query.v.v == 'EventQueryIsKorokComplete'
    by_name = {e.name: e for e in changed.flowchart.events}
    fast['Event51'].nxt.v = by_name['Event24']
    assert serialized(native) == serialized(changed)


def verify_korok_reunion(baseline, prepared):
    from evfl.event import ActionEvent, SubFlowEvent, SwitchEvent
    from evfl.util import make_index

    native, changed = read_flow(baseline), read_flow(prepared)
    graph = changed.flowchart
    nodes = {e.name: e for e in graph.events}
    stock = {e.name: e for e in native.flowchart.events}

    def restore_next(name):
        following = stock[name].data.nxt.v
        nodes[name].data.nxt = make_index(nodes[following.name] if following else None)

    if graph.name == 'KorokCarryPassenger_Pair':
        assert nodes['Event10'].data.cases[0].v is nodes['Event59']
        assert nodes['Event14'].data.nxt.v is nodes['Event31']
        assert nodes['Event31'].data.entry_point_name == 'KorokCarry_Arrived_FromStart'
        restore_next('Event14')
    elif graph.name == 'KorokCarry_Destination':
        assert nodes['Event39'].data.cases[0].v is nodes['Event50']
        assert nodes['Event39'].data.cases[1].v is nodes['Event41']  # companion still out of range
        assert nodes['Event41'].data.nxt.v.data.actor_action.v.v == 'EventTalk'
        assert nodes['Event50'].data.nxt.v is nodes['Event58'].data.nxt.v
        def continuation(node, name):
            assert node.name == name and isinstance(node.data, SwitchEvent)
            assert node.data.actor_query.v.v == stock['Event49'].data.actor_query.v.v
            cases = node.data.cases
            assert set(cases) == {0, 1, 2} and all(c.v is cases[0].v for c in cases.values())
            return cases[0].v
        step = continuation(nodes['Event50'].data.nxt.v, 'PortCampSeedsBegin')
        for expected, param in (
            ('PreGetWindowByActorName', 'ActorName'), ('GetPouchContentByActorNameImpl', 'ActorName'),
            ('PostGetWindowByActorName', 'ActorName'), ('EquipWeaponByActorName', 'EquipmentActorName'),
        ):
            assert step.data.res_flowchart_name == 'GetPouchContent'
            assert step.data.entry_point_name == expected
            assert step.data.params.data == {param: 'Obj_KorokNuts_Bundle_A'}
            step = step.data.nxt.v
        assert step is nodes['Event15'] and step.data.entry_point_name == 'AfterGreeting_KorokCarry'
        assert step.data.nxt.v is nodes['Event21']
        fade = nodes['Event22'].data
        assert fade.actor_action.v.v == 'EventEventFadeIn' and fade.params.data['IsWaitEnd']
        done = continuation(fade.nxt.v, 'PortCampSeedsShow')
        assert done.data.actor_action.v.v == 'EventWait' and done.data.params.data['Frames'] == 1
        assert done.data.nxt.v is None
        assert nodes['Event28'].data.actor_action.v.v == 'EventTriggerRequestAutoSave'
        for name in ('Event50', 'Event58', 'Event15', 'Event22'):
            restore_next(name)
    else:
        assert graph.name == 'Npc_HiddenKorokGround'

        def decisions(chart, entry_name, allow_talk):
            entries = {entry.name: entry.main_event.v for entry in chart.entry_points}
            def walk(event):
                if event is None:
                    return None
                data = event.data
                if isinstance(data, SubFlowEvent):
                    assert not data.res_flowchart_name and data.nxt.v is None
                    return walk(entries[data.entry_point_name])
                cmd = (event.name.removeprefix('PortCamp'), data.actor.v.identifier.name)
                if isinstance(data, SwitchEvent):
                    children = {case: walk(index.v) for case, index in data.cases.items()}
                    return cmd, data.actor_query.v.v, {k: v for k, v in children.items() if v is not None}
                assert isinstance(data, ActionEvent)
                after = walk(data.nxt.v)
                if data.actor_action.v.v in ('EventTalk', 'EventMoveToTargetPosCamera'):
                    assert allow_talk
                    return after
                return cmd, data.actor_action.v.v, data.params.data if data.params else None, after
            return walk(entries[entry_name])

        # Every story flag and branch in the camp follow-up survives. Other callers keep their original script.
        for name in ('AfterGreeting', 'AfterGreeting_KorokCarry'):
            assert decisions(native.flowchart, name, True) == decisions(graph, name, False)
            entry = next(ep for ep in graph.entry_points if ep.name == name)
            origin = next(ep for ep in native.flowchart.entry_points if ep.name == name)
            entry.main_event = make_index(nodes[origin.main_event.v.name])
    graph.events[:] = [e for e in graph.events if not e.name.startswith('PortCamp')]
    assert serialized(native) == serialized(changed)


def verify_world_pickup(baseline, prepared):
    native, changed = read_flow(baseline), read_flow(prepared)
    graph = changed.flowchart
    by_name = {e.name: e for e in graph.events}
    opened, grant, wait = (by_name[key] for key in ('Event20', 'Event15', 'Event21'))
    heart = opened.data.nxt.v.data
    stamina = heart.cases[1].v.data
    for query, source, item in ((heart, 'Event1', 'Obj_HeartUtuwa_A_01'),
                                (stamina, 'Event2', 'Obj_StaminaUtuwa_A_01')):
        assert query.actor.v is grant.data.actor.v
        assert query.actor_query.v is by_name[source].data.actor_query.v
        assert query.params.data == {'ActorName': item}
        assert query.cases[0].v is by_name['PortGrantContainer']
    assert stamina.cases[1].v is grant
    assert grant.data.nxt.v is wait and wait.data.nxt.v is by_name['Event22']
    assert by_name['Event0'].data.nxt.v is wait  # full pouch keeps the native path
    special = heart.cases[0].v.data
    assert special.actor_action.v is grant.data.actor_action.v
    assert special.nxt.v.data.entry_point_name == 'WaitCloseGetWindow'
    release = special.nxt.v.data.nxt.v.data
    assert release.actor.v is grant.data.actor.v
    assert release.actor_action.v.v == 'EventTriggerErasePauseMask'
    assert release.nxt.v is by_name['Event22']

    opened.data.nxt = stamina.cases[1]
    grant.data.actor.v.actions.remove(release.actor_action.v)
    graph.events[:] = [node for node in graph.events if not node.name.startswith('Port')]
    assert serialized(native) == serialized(changed)


# Each family needs a changed active 1.4.3 resource and these original decisions
# or effects. The route comparisons below cover the cases where reachability changes.
FAMILIES = {
    'Battery upgrades': ('Npc_Zonau_Golem_Servant_FirstIsland_22', 'EventTriggerExecuteEnergyGaugeExchange'),
    'Beedle': ('Npc_TripMaster_00', 'EventTriggerSetGameDataBool'),
    'Blood Moons': ('DmF_SY_WorldReset', 'EventWorldResetByBloodyMoon'),
    'Skyview Towers': ('DmF_SY_Cannon', 'EventPlayerOffStopMode'),
    'Chests': ('DmF_SY_Treasurebox', 'EventTriggerTreasureBoxOpened'),
    'Cooking': ('DmF_SY_Cooking', 'EventTriggerCooking'),
    'Device Dispensers': ('DmF_SY_RecycleBox', 'EventRecycleBoxExecuteDropCapsules'),
    'Dye shop': ('DmF_SY_ClothColorChange', 'EventOpenDyeShopSelectMaterialUI'),
    'Great Fairies': ('DmF_SY_FairyWorking', 'EventTriggerRequestAutoSave'),
    'Hestu': ('Npc_OldKorok', ':ExchangeNormal'),
    'Home stable': ('FldObj_LinkHouse_M_01', 'EventCstmHouseCtrlRegisterHorseToLastAccessedHorseRoom'),
    'Koroks': ('DmF_SY_HideCharaDiscovery', 'EventTriggerStartBgmSimple'),
    'Lightroots': ('DmF_SY_CheckPoint', 'EventQueryIsOpenAllCheckPoint'),
    'Cherry trees': ('CaveMasterShintoShrine', 'EventTriggerEmitXLink'),
    'Shops': ('Yorozuya_Kaiwa', 'EventSellToShop'),
    'Shrines': ('DmF_SY_SmallDungeon3Arrive', 'EventOpenDungeonTitle'),
    'Stables': ('HorseInn_Register', 'EventEntrustOutsideOwnedHorse'),
    'Goddess Statues': ('DmF_SY_StatueVenus', ':ExchangeToHeartUtuwaSeq'),
    'Teleport': ('DmF_SY_WarpIn', 'EventWaitCreationFinishedEquipment'),
    'Disguised Yiga': ('Npc_Assassin_002', 'EventQueryPlayerEquipArmorSeries'),
}


def active_versions(data):
    """The game's EventFlowFileEntry dictionary selects the file for a logical name."""
    import struct
    endian, order = ('>', 'big') if data[:2] == b'BY' else ('<', 'little')
    def word(at):
        return struct.unpack_from(endian + 'I', data, at)[0]
    def u24(at):
        return int.from_bytes(data[at:at + 3], order)
    def strings(at):
        offsets = [word(at + 4 + i * 4) for i in range(u24(at+1) + 1)]
        return [data[at + a:at + b - 1].decode() for a, b in zip(offsets, offsets[1:])]
    keys, values = strings(word(4)), strings(word(8))
    def dictionary(at):
        assert data[at] == 0xc1
        result = {}
        for pos in range(at + 4, at + 4 + u24(at + 1) * 8, 8):
            kind, value = data[pos+3], word(pos+4)
            assert kind in (0xc1, 0xa0)
            result[keys[u24(pos)]] = dictionary(value) if kind == 0xc1 else values[value]
        return result
    return dictionary(word(12))['Versions']


def check_presentation(native, variant):
    from evfl.event import SwitchEvent
    name = native.name
    new = {n.name: n for n in variant.events}
    stock = {n.name: n for n in native.events}
    cmd = timings.command
    for node in native.events:
        other = new.get(node.name) or new.get('QuickReceiptRoute' + node.name)
        assert other is not None, (name, node.name)
        if other.name != node.name:
            continue  # verified by restoring the entire receipt-only transformation
        assert cmd(other) == cmd(node), (name, node.name)
        params = getattr(node.data, 'params', None)
        if params:
            differences = {k for k, v in params.data.items() if other.data.params.data[k] != v}
            assert differences <= {'Frames', 'MoveTime', 'FadeFrame', 'IsWaitEnd'}, (name, node.name, differences)
            for k in differences:
                assert other.data.params.data[k] < params.data[k]
    if name == 'DmF_SY_WorldReset':
        for node in variant.events:
            if cmd(node) == 'EventTransition' and 'First' in node.data.params.data['EventName']:
                assert cmd(node.data.nxt.v) == 'EventWorldResetByBloodyMoon'
                break
        else:
            raise AssertionError('missing first Blood Moon')
        assert all(cmd(x.v) == 'EventWorldResetByBloodyMoon' for x in new['Event2'].data.cases.values())
    if name == 'DmF_SY_Cannon':
        assert any(cmd(n) == 'EventPlayerGlide' for n in timings.walk(native, ('End',)))
        assert all(cmd(n) != 'EventPlayerGlide' for n in timings.walk(variant, ('End',)))
        assert {n.name for n in timings.walk(native, ('End_1st',))} == {n.name for n in timings.walk(variant, ('End_1st',))}
    if name == 'DmF_SY_SmallDungeon3Arrive':
        path = timings.walk(variant, (name,))
        assert {'Event8', 'Event12', 'Event62', 'Event1', 'Event24'} <= {n.name for n in path}
        assert new['Event8'].data.nxt.v is new['Event12']
    if name == 'DmF_SY_Cooking':
        assert sum(cmd(n) == 'EventTriggerCooking' for n in variant.events) == 1
        assert all(n.data.params.data['IsWaitEnd'] is False for n in variant.events if cmd(n) == 'EventPlayerCook')
        assert sum(cmd(n) == 'GetPouchContent:GetCookResultWindow' for n in variant.events) == 1
    if name.startswith('Npc_Assassin_'):
        for node in native.events:
            if isinstance(node.data, SwitchEvent):
                assert {k: v.v.name for k, v in node.data.cases.items()} == {
                    k: v.v.name for k, v in new[node.name].data.cases.items()}


def verify(romfs, out):
    index = {x['path']: x for x in json.loads((romfs / 'index.json').read_bytes())['files']}
    zstd = event_resources.zstd
    folder = out / 'streamlined-events'
    timings.prepare(romfs, out)
    manifest = (folder / 'manifest.tsv').read_bytes()
    with (romfs / 'romfs.bin').open('rb') as image:
        def read(path):
            x = index[path]
            image.seek(x['offset'])
            return image.read(x['size'])
        dictionaries = event_resources.dictionaries(read(event_resources.DICTIONARIES))
        def unpack(packed):
            return zstd.decompress(packed, zstd_dict=dictionaries.get(zstd.get_frame_info(packed).dictionary_id))
        versions = active_versions(unpack(read(timings.SOURCE + 'EventFlowFileEntry.Product.143.byml.zs')))
        variants = {}
        for line in manifest.decode('ascii').splitlines():
            alias, size, digest, added = line.split('\t')
            assert alias.startswith(timings.PREFIX) and alias not in index and added == '-'
            blob = (folder / alias).read_bytes()
            assert len(blob) == int(size) and hashlib.sha256(blob).hexdigest() == digest
            path = alias.replace(timings.PREFIX, timings.SOURCE, 1)
            raw = read(path)
            assert hashlib.sha256(raw).hexdigest() == timings.VERIFIED[path]
            native, variant = read_flow(unpack(raw)), read_flow(unpack(blob))
            assert serialized(native) != serialized(variant)
            check_presentation(native.flowchart, variant.flowchart)
            name = native.flowchart.name
            variants[path] = {timings.command(n) for n in variant.flowchart.events}
            timings.timing(native.flowchart)
            old, new = serialized(native), serialized(variant)
            if path in quick_reward_flows.FILES:
                verify_receipt_only(old, new)
            elif name == 'DmF_SY_Treasurebox':
                verify_chest_opening(old, new)
            elif name == 'DmF_SY_Get':
                verify_world_pickup(old, new)
            elif name == 'DmF_SY_HideCharaDiscovery':
                verify_korok_discovery(old, new)
            elif name in ('KorokCarryPassenger_Pair', 'KorokCarry_Destination', 'Npc_HiddenKorokGround'):
                verify_korok_reunion(old, new)
        for group, (name, command) in FAMILIES.items():
            suffix = '.' + versions[name] if name in versions else ''
            active = timings.SOURCE + name + suffix + timings.EXT
            assert active in variants and command in variants[active], (group, active, command)
            print(group, 'OK')
    timings.prepare(romfs, out)
    assert (folder / 'manifest.tsv').read_bytes() == manifest
    for line in manifest.decode().splitlines():
        p, _, digest, _ = line.split('\t')
        assert hashlib.sha256((folder / p).read_bytes()).hexdigest() == digest
    from unittest.mock import patch
    path = timings.SOURCE + 'DmF_SY_WorldReset' + timings.EXT
    with patch.dict(timings.VERIFIED, {path: '0' * 64}):
        timings.prepare(romfs, out)
    after = (folder / 'manifest.tsv').read_bytes().splitlines()
    assert after == [l for l in manifest.splitlines() if b'__PortQuick_DmF_SY_WorldReset.' not in l]
    print(f'{len(variants)} reproducible variants, {len(FAMILIES)} active families; unsupported input stays stock.')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as out:
        verify(Path(sys.argv[1]), Path(out))
