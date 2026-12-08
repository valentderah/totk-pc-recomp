"""Route verified 1.4.3 transactions that award an item before (or without) its receipt."""
import copy


# Original compressed resources, before any presentation changes.
FILES = {'Event/EventFlow/' + k + '.bfevfl.zs': v for k, v in {
    'DisplayShop': 'ad4c5ecee5620e4c835f7116d75c3399b02b7fd1ca4b4ae9cb89f724a1b06cce',
    'DmF_SY_TreasureSpot': '1ad32d609f92d7554a9b38fa15471a1f0f69df31e05b10497e831e5ee3a532c6',
    'NPC_Lanayru001': 'd0cf14acc58116d1822add6771f435c1de86ff63ae2f49ffcca6bebcdb524ffb',
    'Npc_HatenoVillage025': 'a101a0214cb0d960bb6c6796281988b60e899b4228be44945dc8d2b676eb97b3',
    'Npc_Zonau_Golem_Servant_FirstIsland_21': '1c455a53871e636063ce32e8210f6563ba1dcd6ae7efe5343e6b80503ac2207b',
    'Npc_Zonau_Golem_Servant_Minus0012': 'fc5b607fb6a64c80447d19da78ff1d3cddf85a80b5fe310b12d2a4f8d733363c',
    'Npc_oasis012': '07c5eb19bf7b334fadecec1adb3ef32cae6208d032c67ebb9a4eb2958db26a60',
}.items()}


def add_branches(flow):
    from evfl.container import Container
    from evfl.event import ActionEvent, Event, SubFlowEvent, SwitchEvent
    from evfl.util import make_index, make_rindex

    original = list(flow.events)
    stock_steps = {'EventTriggerSetSoldGoodsFor3DShop', 'EventTriggerSetAttentionForbidSaleFor3DShop', 'EventWait'}

    def action(event):
        return event.data.actor_action.v.v if event and isinstance(event.data, ActionEvent) else ''

    def subflow(event, entry):
        return (event and isinstance(event.data, SubFlowEvent) and
                event.data.res_flowchart_name == 'GetPouchContent' and event.data.entry_point_name == entry)

    def add(name, data, following):
        event = Event()
        event.name, event.data = name, data
        data.nxt = make_index(following)
        flow.events.append(event)
        return event

    def presentation(name, entry, params, following):
        data = SubFlowEvent()
        data.res_flowchart_name, data.entry_point_name = 'GetPouchContent', entry
        if params:
            data.params = Container()
            data.params.data.update(params)
        return add(name, data, following)

    for award in original:
        kind = action(award)
        if kind not in ('EventBuyFromShopFor3DShop', 'EventTriggerAddOrRemovePouchContent'):
            continue
        shop = kind == 'EventBuyFromShopFor3DShop'
        p = award.data.params.data
        if not shop and (p.get('Num') != 1 or p.get('IsEquipDIrect') or p.get('IsSetOnlyEquipIndex')):
            continue
        # The successful route has already passed this stock capacity check. Reuse its
        # own actor and parameters. An unsuccessful check always takes the untouched route.
        def matches(event):
            q = event.data
            if not isinstance(q, SwitchEvent):
                return False
            if shop:
                return q.actor_query.v.v == 'EventQueryCheckPouchVacancyForBuying' and q.actor.v is award.data.actor.v
            return (q.actor_query.v.v == 'EventQueryCanAddToPorch' and
                    q.params.data.get('Actor') == p.get('Actor') and q.params.data.get('Num') == 1)

        gate = next((e.data for e in original if matches(e)), None)
        if gate is None:
            continue
        suffix = award.name
        following = award.data.nxt.v
        bookkeeping = []
        while action(following) in stock_steps:
            bookkeeping.append(following)
            following = following.data.nxt.v
        # Replace an existing late window exactly once. Keep currency, stock, waits,
        # conversations and progression on their original execution paths.
        existing_open = subflow(following, 'OpenGetWindowByActorName')
        existing_display = subflow(following, 'DisplayGetWindowByGameData')
        if existing_open or existing_display:
            following = following.data.nxt.v
        if not existing_open:
            following = presentation('QuickReceiptWait' + suffix, 'WaitCloseGetWindow', {}, following)
        for step in reversed(bookkeeping):
            following = add('QuickReceipt' + suffix + step.name, copy.copy(step.data), following)
        fast_award = add('QuickReceiptGrant' + suffix, copy.copy(award.data), following)
        params = {'GameDataName': 'Shop_SelectItemName'} if shop else {'ActorName': p['Actor'], 'IsEnableOpenPouch': True}
        params['IsSuccess'] = True
        window = presentation('QuickReceiptOpen' + suffix, 'OpenGetWindowBy' + ('GameData' if shop else 'ActorName'),
                              params, fast_award)
        stock = add('QuickReceiptStock' + suffix, award.data, award.data.nxt.v)
        award.data = copy.copy(gate)
        award.name = 'QuickReceiptRoute' + suffix
        award.data.cases = {0: make_rindex(stock), 1: make_rindex(stock), 2: make_rindex(window)}


def open_chest_without_lid_wait(flow):
    """Let the chest play its own AS while the successful transaction runs."""
    from evfl.event import ActionEvent, Event
    from evfl.util import make_index, make_rindex

    events = {e.name: e for e in flow.events}

    def duplicate(source, following):
        event = Event()
        event.name = 'PortChest' + source.name
        event.data = copy.copy(source.data)
        if hasattr(event.data, 'nxt'):
            event.data.nxt = make_index(following)
        flow.events.append(event)
        return event

    # Success calls Open and then the original award. Other callers of Open,
    # including Failed and Success_DisplayOnly, keep the full choreography.
    success = events['Event67'].data
    open_call = success.cases[0].v.data
    facing = events['Event16']
    choose = duplicate(facing, None)
    choose.data.cases = {}
    for direction, edge in facing.data.cases.items():
        fork = edge.v
        new_fork = duplicate(fork, None)
        new_fork.data.forks = list(fork.data.forks)
        for i, lane in enumerate(fork.data.forks):
            wait = lane.v
            if not isinstance(wait.data, ActionEvent) or wait.data.actor_action.v.v != 'EventWait':
                continue
            lid = wait.data.nxt.v
            assert lid.data.actor_action.v.v == 'EventPlayAS'
            opening = duplicate(lid, None)
            opening.data.params = copy.deepcopy(lid.data.params)
            opening.data.params.data['IsWaitEnd'] = False
            new_fork.data.forks[i] = make_rindex(duplicate(wait, opening))
            break
        else:
            raise ValueError('missing chest lid animation')
        # Join Link's own approach animation, then grant immediately. Other entries
        # can still call the original Open and wait for the full lid and final hold.
        new_fork.data.join = make_rindex(duplicate(fork.data.join.v, open_call.nxt.v))
        choose.data.cases[direction] = make_rindex(new_fork)

    start = choose
    for name in ('Event49', 'Event19', 'Event42', 'Event24'):
        start = duplicate(events[name], start)
    setup = duplicate(events['Event23'], None)
    setup.data.join = make_rindex(start)
    success.cases[0] = make_rindex(duplicate(events['Event22'], setup))


def skip_korok_discovery_greeting(flow):
    from evfl.util import make_index

    events = {event.name: event for event in flow.events}
    mark_talked = events['Event51'].data
    greeting = events['Event35'].data
    award = events['Event10']
    assert mark_talked.actor_action.v.v == 'EventTriggerSetHaveTalked'
    assert mark_talked.nxt.v.data.nxt.v is events['Event35']
    assert greeting.entry_point_name == 'Greetings' and greeting.nxt.v is award
    assert award.data.params.data['ActorName'] == 'Obj_KorokNuts'
    # The post-award entry handles story-specific dialogue and progression.
    mark_talked.nxt = make_index(award)


def skip_korok_reunion_dialogue(flow):
    from evfl.container import Container
    from evfl.event import Event
    from evfl.util import make_index, make_rindex

    nodes = {event.name: event for event in flow.events}
    if flow.name == 'KorokCarryPassenger_Pair':
        greeting = nodes['Event30']
        assert greeting.data.nxt.v.data.entry_point_name == 'KorokCarry_Arrived_FromStart'
        assert nodes['Event14'].data.nxt.v is greeting
        nodes['Event14'].data.nxt = greeting.data.nxt
        return
    if flow.name == 'Npc_HiddenKorokGround':
        _quiet_korok_reward_followups(flow)
        return

    assert flow.name == 'KorokCarry_Destination'
    award = nodes['Event26'].data
    seed = award.params.data['ActorName']
    assert award.res_flowchart_name == 'GetPouchContent' and seed == 'Obj_KorokNuts_Bundle_A'
    assert award.nxt.v is nodes['Event15']
    assert nodes['Event15'].data.entry_point_name == 'AfterGreeting_KorokCarry'
    # Keep the native pre/grant/post/equip sequence. The grant opens NumDisplay for this
    # bundle and the post step closes it. A modal item window and its wait are a separate pair.
    first = award.nxt.v
    for entry, parameter in (
        ('EquipWeaponByActorName', 'EquipmentActorName'),
        ('PostGetWindowByActorName', 'ActorName'),
        ('GetPouchContentByActorNameImpl', 'ActorName'),
        ('PreGetWindowByActorName', 'ActorName'),
    ):
        step = Event()
        step.name = 'PortCamp' + entry
        step.data = copy.copy(award)
        step.data.entry_point_name = entry
        step.data.params = Container()
        step.data.params.data[parameter] = seed
        step.data.nxt = make_index(first)
        flow.events.append(step)
        first = step

    # The native handover grants and saves before fading out to clear the camp.
    # Bracket its presentation so the HUD can show the delta after the fade-in.
    def marker(name, target):
        node = Event()
        node.name = name
        node.data = copy.copy(nodes['Event49'].data)
        node.data.cases = {i: make_rindex(target) for i in range(3)}
        flow.events.append(node)
        return node

    begin = marker('PortCampSeedsBegin', first)
    for name in ('Event50', 'Event58'):
        assert nodes[name].data.nxt.v is nodes['Event49']
        nodes[name].data.nxt = make_index(begin)
    nodes['Event15'].data.nxt = make_index(nodes['Event21'])
    fade = nodes['Event22'].data
    assert fade.actor_action.v.v == 'EventEventFadeIn' and fade.params.data['IsWaitEnd']
    done = Event()
    done.name = 'PortCampDone'
    done.data = copy.copy(nodes['Event14'].data)
    done.data.params = copy.deepcopy(done.data.params)
    done.data.params.data['Frames'] = 1
    done.data.nxt = make_index(None)
    flow.events.append(done)
    fade.nxt = make_index(marker('PortCampSeedsShow', done))


def _quiet_korok_reward_followups(flow):
    from functools import cache
    from evfl.event import ActionEvent, Event, SubFlowEvent, SwitchEvent
    from evfl.util import make_index, make_rindex

    entries = {entry.name: entry for entry in flow.entry_points}

    @cache
    def quiet(node):
        if node is None:
            return None
        data = node.data
        if isinstance(data, SubFlowEvent):
            assert not data.res_flowchart_name and data.nxt.v is None
            return quiet(entries[data.entry_point_name].main_event.v)
        if isinstance(data, ActionEvent):
            after = quiet(data.nxt.v)
            if data.actor_action.v.v in ('EventTalk', 'EventMoveToTargetPosCamera'):
                return after
            if after is data.nxt.v:
                return node
            replacement = copy.copy(data)
            replacement.nxt = make_index(after)
        else:
            assert isinstance(data, SwitchEvent)
            targets = {case: quiet(link.v) for case, link in data.cases.items()}
            if all(targets[case] is link.v for case, link in data.cases.items()):
                return node
            replacement = copy.copy(data)
            replacement.cases = {case: make_rindex(target) for case, target in targets.items() if target is not None}
        result = Event()
        result.name, result.data = 'PortCamp' + node.name, replacement
        flow.events.append(result)
        return result

    for name in ('AfterGreeting', 'AfterGreeting_KorokCarry'):
        entry = entries[name]
        entry.main_event = make_index(quiet(entry.main_event.v))


def release_container_pickup_pause(flow):
    """Only heart and stamina containers need a live gauge during PostGetWindow."""
    from evfl.common import StringHolder
    from evfl.event import ActionEvent, Event
    from evfl.util import make_index, make_rindex

    events = {event.name: event for event in flow.events}
    opened, grant, wait = (events[key] for key in ('Event20', 'Event15', 'Event21'))
    assert (opened.data.nxt.v is grant and grant.data.nxt.v is wait
            and grant.data.actor_action.v.v == 'EventTriggerAddOwnToPouch'
            and wait.data.entry_point_name == 'WaitCloseGetWindow'
            and wait.data.nxt.v is events['Event22'])
    performer = grant.data.actor.v
    action = StringHolder('EventTriggerErasePauseMask')
    performer.actions.append(action)

    def event(name, data):
        node = Event()
        node.name, node.data = name, data
        flow.events.append(node)
        return node

    release = event('PortReleaseContainerPause', ActionEvent())
    release.data.actor = make_rindex(performer)
    release.data.actor_action = make_rindex(action)
    release.data.nxt = wait.data.nxt
    container_wait = event('PortWaitContainer', copy.copy(wait.data))
    container_wait.data.nxt = make_index(release)
    container_grant = event('PortGrantContainer', copy.copy(grant.data))
    container_grant.data.nxt = make_index(container_wait)

    # Identify the live actor before granting it. Every other successful pickup
    # follows the original grant, close, post-processing and player notification.
    following = grant
    for source, name in (('Event2', 'PortCheckStamina'), ('Event1', 'PortCheckHeart')):
        check = event(name, copy.copy(events[source].data))
        assert check.data.actor_query.v.v == 'EventQueryCheckOwnActorName'
        check.data.cases = {0: make_rindex(container_grant), 1: make_rindex(following)}
        following = check
    opened.data.nxt = make_index(following)
