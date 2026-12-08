"""Prepare optional presentation variants directly from the player's 1.4.3 EventFlows."""
import hashlib
import io
import json

import evfl
from evfl.event import ActionEvent, ForkEvent, SubFlowEvent, SwitchEvent
from evfl.util import make_index, make_rindex

import event_resources
import quick_reward_flows as rewards

SOURCE = 'Event/EventFlow/'
PREFIX = SOURCE + '__PortQuick_'
EXT = '.bfevfl.zs'

# Interaction choices inspired by Bigfish1991's Streamlined Repetitive Events.
# An empty entry list selects the whole presentation. Entries limit changes in shared
# NPC files, e.g. the seed exchange without touching Hestu's dance or first encounter.
SCENES = {
    'Npc_Zonau_Golem_Servant_FirstIsland_22': ('BatteryExchange_Common', 'GetAndFinish', 'GetAndFinish0'),
    'DmF_SY_Cannon': ('C02', 'C03', 'C05', 'End', 'Camera_Right', 'Camera_UpRight', 'Camera_UpLeft'),
    'DmF_SY_Cooking': (),
    'DmF_SY_RecycleBox': (),
    'DmF_SY_ClothColorChange': ('Deying_main', 'Bleaching_main', 'Outro'),
    'Dm_SY_0034': ('Enter', 'Fly', 'DoorOpen'),
    'DmF_SY_FairyWorking': ('0to1', '1to2', '2to3', '3to4'),
    'Npc_OldKorok': ('AddExpandCount', 'ReturnSel_AfterExpand', 'ExchangeNormal'),
    'FldObj_LinkHouse_M_01': ('HorseSelectReturn',),
    'DmF_SY_HideCharaDiscovery': (),
    'DmF_SY_CheckPoint': (),
    'CaveMasterShintoShrine': (),
    'DmF_SY_SmallDungeon1Open': (),
    'DmF_SY_SmallDungeon3Arrive': (),
    'DmF_SY_SmallDungeonGoal': (),
    'Dm_SY_0022': (), 'Dm_SY_0024': (), 'Dm_SY_0026': (),
    'HorseInnMaster': ('TakeStart', 'TakeHorse', 'EntrustHorse', 'TalkEnd_OutSide', 'UmaCustomize'),
    'HorseInnMaster_InnStart': (), 'HorseInn_Register': (), 'HorseInn_RewardItemPresent': (),
    'PhotoSpot_Challenge_02': (),
    'DmF_SY_StatueVenus': ('GetAndFinish', 'heart', 'ganbari', 'GetSageSoulPlus_C01'),
    'DmF_SY_WarpIn': (), 'DmF_SY_WarpOut': (),
    'Dm_SY_0004': (), 'DisguiseAssassin': ('C01', 'C02', 'C03', 'C04', 'C05'),
}


def command(node):
    if node is None:
        return ''
    data = node.data
    if isinstance(data, ActionEvent):
        return data.actor_action.v.v
    if isinstance(data, SwitchEvent):
        return data.actor_query.v.v
    if isinstance(data, SubFlowEvent):
        return data.res_flowchart_name + ':' + data.entry_point_name
    return ''


def walk(flow, entries):
    by_entry = {e.name: e.main_event.v for e in flow.entry_points}
    pending = [by_entry[e] for e in entries if e in by_entry]
    seen = set()
    while pending:
        node = pending.pop()
        if node is None or node in seen:
            continue
        seen.add(node)
        data = node.data
        if isinstance(data, SwitchEvent):
            pending.extend(ref.v for ref in data.cases.values())
        elif isinstance(data, ForkEvent):
            pending.append(data.join.v)
            pending.extend(ref.v for ref in data.forks)
        else:
            pending.append(data.nxt.v)
            # Shared subroutines may also be used by a story or first visit. Only
            # change their bodies if the caller explicitly listed their entry.
    return seen


def shorten_beats(flow):
    entries = SCENES.get(flow.name, ())
    for node in walk(flow, entries) if entries else flow.events:
        kind = command(node)
        if kind == 'EventWait':
            key = 'Frames'
        elif kind in ('EventMoveToTargetPosCamera', 'EventMoveCameraToSavePoint'):
            key = 'MoveTime'
        elif kind == 'EventTriggerPlayerSetModelWarpEffect':
            key = 'FadeFrame'
        else:
            continue
        p = node.data.params.data
        value = p.get(key)
        if type(value) in (float, int) and value > 6:
            p[key] = type(value)(min(10, max(3, value // 8)))


def plain_line(node):
    return command(node) == 'EventTalk' and node.data.params.data.get('ChoiceNumber') == 0


def trim_shop_thanks(flow):
    for node in flow.events:
        if command(node) == 'EventSellToShop':
            after = node.data.nxt.v
            if command(after) == 'EventQueryRandomChoice4':
                lines = [case.v for case in after.data.cases.values()]
                if lines and all(plain_line(line) for line in lines):
                    ends = {line.data.nxt.v for line in lines}
                    if len(ends) == 1 and command(next(iter(ends))).endswith(':Sell_ChoiceWait'):
                        node.data.nxt = lines[0].data.nxt
    for entry in flow.entry_points:
        if entry.name in ('EndTalk', 'EndTalk_Kurari') and plain_line(entry.main_event.v):
            following = entry.main_event.v.data.nxt
            if command(following.v) == 'EventRequestQuit':
                entry.main_event = following


def timing(flow):
    name = flow.name
    if name in SCENES or name.startswith('Npc_Assassin_'):
        shorten_beats(flow)
    if name == 'DmF_SY_WorldReset':
        # The repeat movie and first movie all converge on the world reset.
        for node in flow.events:
            if command(node) != 'EventQueryIsGameDataBool':
                continue
            branches = [r.v for r in node.data.cases.values()]
            if len(branches) == 2 and all(command(b) == 'EventTransition' and
                    command(b.data.nxt.v) == 'EventWorldResetByBloodyMoon' for b in branches):
                for key, branch in node.data.cases.items():
                    node.data.cases[key] = make_rindex(branch.v.data.nxt.v)
    elif name == 'DmF_SY_Cannon':
        for node in walk(flow, ('End',)):
            if command(node) == 'EventPlayerOffStopMode' and command(node.data.nxt.v) == 'EventPlayerGlide':
                node.data.nxt = make_index(None)
    elif name == 'DmF_SY_SmallDungeon3Arrive':
        # Take the game's post-skip placement on the interior side of the door.
        nodes = {e.name: e for e in flow.events}
        if (command(nodes['Event59']) == 'EventTriggerSkipAcceptStart' and
                command(nodes['Event12']) == 'EventSoundReleaseDucking' and
                command(nodes['Event62']) == 'EventEventFadeOut'):
            nodes['Event8'].data.nxt = make_index(nodes['Event12'])
            nodes['Event12'].data.nxt = make_index(nodes['Event62'])
    elif name == 'DmF_SY_FairyWorking':
        for key in ('0to1', '1to2', '2to3', '3to4'):
            start = next(e.main_event.v for e in flow.entry_points if e.name == key)
            if command(start) == ':Ready' and isinstance(start.data.nxt.v.data, ForkEvent):
                end = start.data.nxt.v.data.join.v.data.nxt.v
                if command(end) == 'EventTriggerSkipEnd' and command(end.data.nxt.v) == 'EventQueryIsEventSkipedMostRecent':
                    # Ready registers the skip scope. End it normally before running native cleanup.
                    start.data.nxt = make_index(end)
                    end.data.nxt.v.data.cases[1] = end.data.nxt.v.data.cases[0]
    elif name == 'Npc_TripMaster_00':
        for node in flow.events:
            if plain_line(node) and command(node.data.nxt.v) == 'EventTriggerSetGameDataBool':
                dest = node.data.nxt.v
                if dest.data.params.data.get('GameDataName') == 'isTrade_TripMaster':
                    for other in flow.events:
                        if isinstance(other.data, SwitchEvent):
                            for key, ref in other.data.cases.items():
                                if ref.v is node:
                                    other.data.cases[key] = make_rindex(dest)
    elif name == 'Npc_OldKorok':
        for node in walk(flow, ('ExchangeNormal',)):
            if command(node) == 'EventQueryIsOnRecentTalkFlag':
                first, repeat = (node.data.cases[k].v for k in (0, 1))
                if plain_line(repeat) and repeat.data.nxt.v is first:
                    node.data.cases[1] = make_rindex(first)
    elif name == 'DmF_SY_Cooking':
        for node in flow.events:
            if command(node) in ('EventPlayerCook', 'EventPlayPreCookingAS'):
                node.data.params.data['IsWaitEnd'] = False
    elif name == 'DmF_SY_HideCharaDiscovery':
        nodes = {e.name: e for e in flow.events}
        for fork, camera in (('Event37', 'Event4'), ('Event48', 'Event53')):
            data = nodes[fork].data
            lane, = [i for i, ref in enumerate(data.forks) if ref.v is nodes[camera]]
            data.forks[lane] = make_rindex(nodes['Event47'])  # native no-op lane, same join
    elif name.startswith('Npc_Assassin_'):
        # Keep disguise checks, choices and sound. Once the reveal starts, the
        # parallel close-up and its last noninteractive line can finish together.
        for node in flow.events:
            if command(node) != 'Dm_SY_0004:Sound_AssassinAppear':
                continue
            fork = node.data.nxt.v
            if fork is None or not isinstance(fork.data, ForkEvent):
                continue
            dest = fork.data.join.v.data.nxt.v
            def presentation(e):
                if e is None:
                    return True
                if isinstance(e.data, SwitchEvent):
                    return command(e) == 'EventQueryIsGameDataBoolExp' and all(
                        presentation(ref.v) for ref in e.data.cases.values())
                return (plain_line(e) or command(e) == 'EventMoveToTargetPosCamera') and presentation(e.data.nxt.v)
            if command(dest).startswith('Dm_SY_0004:Dm_SY_0004') and all(presentation(ref.v) for ref in fork.data.forks):
                node.data.nxt = make_index(dest)
    elif name in ('DisplayShop', 'Yorozuya_Kaiwa'):
        trim_shop_thanks(flow)


def change(flow, filename):
    timing(flow)
    name = flow.name
    if filename in rewards.FILES:
        rewards.add_branches(flow)
    if name == 'DmF_SY_Treasurebox':
        rewards.open_chest_without_lid_wait(flow)
    elif name == 'DmF_SY_Get':
        rewards.release_container_pickup_pause(flow)
    elif name == 'DmF_SY_HideCharaDiscovery':
        rewards.skip_korok_discovery_greeting(flow)
    elif name in ('KorokCarryPassenger_Pair', 'KorokCarry_Destination', 'Npc_HiddenKorokGround'):
        rewards.skip_korok_reunion_dialogue(flow)


def serialize(event):
    out = io.BytesIO()
    if not event.write(out):
        raise ValueError('could not serialize EventFlow')
    return out.getvalue()


def prepare(romfs, out):
    folder = out / 'streamlined-events'
    index = {x['path']: x for x in json.loads((romfs / 'index.json').read_bytes())['files']}
    zstd = event_resources.zstd
    rows = []
    with (romfs / 'romfs.bin').open('rb') as image:
        def read(path):
            entry = index[path]
            image.seek(entry['offset'])
            return image.read(entry['size'])
        dictionaries = event_resources.dictionaries(read(event_resources.DICTIONARIES))
        for path, digest in sorted(VERIFIED.items()):
            if path not in index:
                continue
            packed = read(path)
            if hashlib.sha256(packed).hexdigest() != digest:
                continue
            filename = path[len(SOURCE):]
            d = dictionaries[zstd.get_frame_info(packed).dictionary_id]
            f = evfl.EventFlow()
            f.read(zstd.decompress(packed, zstd_dict=d))
            before = serialize(f)
            change(f.flowchart, path)
            after = serialize(f)
            if before == after:
                continue
            data = zstd.compress(after, level=10, zstd_dict=d)
            alias = PREFIX + filename
            event_resources.write_if_changed(folder / alias, data)
            rows.append(f'{alias}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\t-\n')
    event_resources.write_if_changed(folder / 'manifest.tsv', ''.join(rows).encode('ascii'))


# Digests of the supported original 1.4.3 resources. A modified input stays on its native route.
VERIFIED = {SOURCE + name + EXT: digest for name, digest in {
    'CaveMasterShintoShrine': 'c2147abed9afa854954327b517f810e077b5821287064016fdefd18b5a4c76fc',
    'DisguiseAssassin.101': '4151108117db24b53db2e99e116c1f3e054bee9c08988a69229a83489e7b9136',
    'DisplayShop': 'ad4c5ecee5620e4c835f7116d75c3399b02b7fd1ca4b4ae9cb89f724a1b06cce',
    'DmF_SY_Cannon.110': '91c4c94bc9a25f0a918c05b1e567d2471b86fbd0605494ec5679d7566b6ea45d',
    'DmF_SY_CheckPoint.101': '4b47f6b051657d43ba0ba75c6c3b67a65067172ececc7d5d24cae7dece1e942e',
    'DmF_SY_ClothColorChange.110': '69cc12036fe2a01e1e29080f5853fd4aaa9339514847ad43f83ce8f3bc4c2252',
    'DmF_SY_Cooking.101': 'bc4842f4601b5ac5e5fb3b9c617aaf1bce2560280ef16a761318f5b130ac6098',
    'DmF_SY_FairyWorking.101': '073c07d02a723692168c5a35fe479482fe9f04d0002fc63049e9adcc5f1b57db',
    'DmF_SY_Get': '2227edb548c8d5bc9414f29b551d02072963dbc209a2ec286b55ab2dc07c3cb8',
    'DmF_SY_HideCharaDiscovery.101': '5cd6d3ad29ef7e076140f4b705026bbe7f65a6b4aaacb25ad26b954c5ec968a2',
    'DmF_SY_HideCharaDiscovery': '194b81dfd004ab161461c52466be18a5569696c75d8f8b0f37eac1ba026c3fa9',
    'DmF_SY_RecycleBox.101': 'b6577f93dc1a1990fef38b14187e0d7a5967a599716b5f98adc2bddd065590cc',
    'DmF_SY_SmallDungeon1Open.101': 'a06e6c11f2cb7f75abf10521fdd6162d1e7604768cfd4f5eb436a59b436b18af',
    'DmF_SY_SmallDungeon3Arrive.101': '4d8809c3476afc67949107ba03dd17e9907788716109fbb19ff4560d848a452a',
    'DmF_SY_SmallDungeonGoal.101': '655836e32c0d84c2c24c32f9d06f3a13fad83d679dbf30d83c0d1a478a3b09bb',
    'DmF_SY_StatueVenus.110': 'f286db6edb8627f1479f00dd935186ef88855b028c44c5af70b266ba81111f19',
    'DmF_SY_TreasureSpot': '1ad32d609f92d7554a9b38fa15471a1f0f69df31e05b10497e831e5ee3a532c6',
    'DmF_SY_Treasurebox.110': 'c99e9517c98c0e153c7ebb91afc71b0658c66f815c2f0fe02b17c9168c980aa9',
    'DmF_SY_WarpIn.110': 'f6b6845481c17ce1a748759e378d04a6f2a1e186915645646103f7b269618a42',
    'DmF_SY_WarpOut': '09824107cbf869796e45e2899853a45c3e4f38f771f46e14e7dda5d821488314',
    'DmF_SY_WorldReset': '8ff3a0891a970d42e3763c4dd8041639166d9be1be8c96eb9a77f100ab03dbd3',
    'Dm_SY_0004': 'e9fa2e108e83f30d88270ff48beb2ef3c3e91899c5fcc0e6c71158716ff31834',
    'Dm_SY_0022.101': 'e2bf47394380739c8039fb96b1eefd3450ab43f6e317f9700bf5317a3aaa0c78',
    'Dm_SY_0022': '017feb69ea978c38b95c9f8771816701f30648f77707df7ff7763e9cf628b3cd',
    'Dm_SY_0024': '46d08a5cda8a6ea0163ea521b5f4dd9f027afff8cf47de12c629f0f96f769298',
    'Dm_SY_0026': '91528a7d0e5d5abae59defff637116c41b816ced86b2730b23d6489344055024',
    'Dm_SY_0034.101': '26880aecfc88773f31992b8e0a02a8dbbac64dd22bc293b01b67701428a7e564',
    'FldObj_LinkHouse_M_01.110': '461b60e263fe34dd94ac3bdeefa43c8b6b4becd575045d15154c438fe83d8134',
    'HorseInnMaster.101': '8da134ddf50771f90aac3c1192ea47488d05adc3ded5ef2e5b82c53a5aa881d6',
    'HorseInnMaster_InnStart.110': 'ef3ea547a3e1250c905b0a3782f98b9a6753dd2f923475556b709b926c74837d',
    'HorseInn_Register': 'a06bc8c9647b4df2fd43a039194648cb84ece78952f96bcec9a2169be608b73a',
    'HorseInn_RewardItemPresent': '3a64ea3a8fd564773ca6796a39e30cb73ee451c38da97908e34dc85aef3c9dcd',
    'KorokCarryPassenger_Pair.101': 'b7b84f2c20d7421caf6ed8d0ab5ac8eac8bc23ab3b770e840786ce7f81fd8615',
    'KorokCarryPassenger_Pair': '03cd6ccbbb923c6078211e6d7e20fa9a9a25fbcf141a7215a6c4b95626041905',
    'KorokCarry_Destination.130': 'fadb7a68703a5ab6e10bea0c02e61d61d3712f95092c9242c56ba61b8d564b8c',
    'KorokCarry_Destination': '21f11df5bfc4427a4c252bfdb4cd6ae9a4dea614fa69087b1cb91f44f3697921',
    'NPC_Lanayru001': 'd0cf14acc58116d1822add6771f435c1de86ff63ae2f49ffcca6bebcdb524ffb',
    'Npc_Assassin_001.101': '6e145a947cee598c76e2374a03cd6199397801856ecc69c41b8e27abd9c2cb94',
    'Npc_Assassin_002.101': '38a402f2768d98780b9ccf847872dfcd79a7015542db4da238b3225b555b0e36',
    'Npc_Assassin_003.101': 'bf55006e4940af5765690af278208806914f900a040009ba7ccf1b97a02b22a5',
    'Npc_Assassin_004.101': 'cfae6544b66789aed5bd72944e3170a4d11d065434134e998c34c1c9e24d65eb',
    'Npc_Assassin_005.101': 'ab3ac861228df783085dccd8db84a1f4e81ca385d89cc800d4948f4718391059',
    'Npc_Assassin_006': '4b9f9be626dc6cf99e8a3f56b7608937148bbe97116a32887d96e60a7c9c9bae',
    'Npc_Assassin_007': '597e3084aa34f8e6a4d41b9271c78b8b7b116b6eda28315e59405213abe9ba66',
    'Npc_Assassin_008.101': '160441f6c4070a0c6e57918cf9609c78bc598b20ed58d5d361bc4718a023b488',
    'Npc_Assassin_009.101': 'd9eab2675e0d28fdc7551f8c213ecb51e5539afd523139960393ed70cb06df5b',
    'Npc_Assassin_010.101': 'e6e79401777471f31da0651e416abd36b3db65151b93c339a70879eadfc9832d',
    'Npc_Assassin_011': 'e05530c71a8e418bab0e6f48874aa827f993412dd791cf732e6ea4053a4e5a26',
    'Npc_Assassin_012': 'e57c1a1a1b4de810e998df9e4bcbdab89669901303d8d2ba8d510bd777f1ef03',
    'Npc_Assassin_013': '8f1f183e6ed4c6f8079f84c921682e3d99d907a97e64140f5ad63fbc9aca74b8',
    'Npc_Assassin_014': 'b69b4ff2631e5207cf1c6d17bcf50bd8a637a53d24e5d4aa33229be2a5ea1f19',
    'Npc_Assassin_015': 'cf683200926d67fa1e7df8bfb9e18623a13ae1161f42553a8976ce6fff44c12f',
    'Npc_Assassin_016': 'e07de1c4d785825576a3aff22c42d8c31698844e80833dcba8aa8a9416d7c824',
    'Npc_Assassin_017': '10d60343f8cb6993ec4e66350d1034faa82ffaa689f1f37ccabaf151ae8842e3',
    'Npc_Assassin_018': 'e32ea941d732fb6079ab2297a0372aebb8bc3d235b4727335c7ab6b2070843d6',
    'Npc_Assassin_019': '50fed552c894683415f3a42087c70ba4e25a17f0e992e876be3a7a689ca70aa5',
    'Npc_Assassin_020': '827afab355c8af13da1092ab800735ba98c738c113ba5c49c145e9e9ea468ce4',
    'Npc_Assassin_021': '8e26a0181b07866bbcadbe15d8f70316f4a2aff1e2bd07296ceee17a15fac4ec',
    'Npc_Assassin_022': '97eabd0bd99f24d3d980cabb57b931595d21b7dfc9d432e26a35e18bdf6439c4',
    'Npc_Assassin_023': '46aa7b7dec7bd54d7c76949f21ddd4091143971267006b7c066075477c374ac6',
    'Npc_HatenoVillage025': 'a101a0214cb0d960bb6c6796281988b60e899b4228be44945dc8d2b676eb97b3',
    'Npc_HiddenKorokGround': '657cfcd31e330ea94c883afc6653e57fac168dd754dc55891b3469ba7cd2541e',
    'Npc_OldKorok': 'f0a09a700236d3a082bf2c931331dcfd6287ededf536e7216a3b07991d689af7',
    'Npc_TripMaster_00': '687ec2aadbac263bfc4130644a58f1b1cda72b06f30b8239b6ab28e6ac433d8c',
    'Npc_Zonau_Golem_Servant_FirstIsland_21': '1c455a53871e636063ce32e8210f6563ba1dcd6ae7efe5343e6b80503ac2207b',
    'Npc_Zonau_Golem_Servant_FirstIsland_22': '4ed538fa3291b7202200d5d9562e101d787ecacc91f5622f43f68dc457c50dfc',
    'Npc_Zonau_Golem_Servant_Minus0012': 'fc5b607fb6a64c80447d19da78ff1d3cddf85a80b5fe310b12d2a4f8d733363c',
    'Npc_oasis012': '07c5eb19bf7b334fadecec1adb3ef32cae6208d032c67ebb9a4eb2958db26a60',
    'PhotoSpot_Challenge_02.101': '5863940e6f0136695ae0ae2c5b5e6daedfb374afc782a0b70211c07163bf6b27',
    'Yorozuya_Kaiwa.101': '0af8d9e26002267c62baf4c6f302c5d73a512cb722f7e4e2f2d34e461a53ac11',
}.items()}
