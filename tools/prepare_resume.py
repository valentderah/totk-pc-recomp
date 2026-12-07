"""Build the optional 1.4.3 start sequences from the player's own RomFS. No game assets are shipped."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile
import uuid

from ainb import AINB

# Inspired by HanSoloBlaster's Straight to Gameplay. Use the game's caption manager and latest-save query.
ORIGINAL = {
    'BeforeTitle.module': 'f841259e691464d063919f244a54d8e6db8e0d3dceef7b0ecffa7f746fcecaa0',
    'NormalTitle.module': '2153cdf66cb35d2035456f07a93ee83bdd97c7af6c14a0daf961c8f1e2ccbc84',
    'NormalTitle.140.module': '7af883569741c09e6b1b8b078df1ccce031165b36bb2105aecdd98363f875fad',
}

def child(index):
    return {'Node Index': index, 'Name': ''}

def action(nodes, name, query=False):
    index = len(nodes)
    node = {'Node Index': index, 'Node Type': 'UserDefined', 'Name': name,
            'GUID': str(uuid.uuid5(uuid.NAMESPACE_URL, 'totk-recomp/resume-latest/' + name)),
            'Flags': ['Is Query'] if query else [], 'Queries': [], 'Attachments': [],
            'Properties': {}, 'Parameters': {'Inputs': {}, 'Outputs': {}}, 'XLink Actions': [], 'Plugs': {}}
    nodes.append(node)
    return node

def prop(name, value):
    return {'Name': name, 'Default Value': value, 'Flags': []}

def input_arg(name, value, source=-1):
    return {'Name': name, 'Default Value': value, 'Node Index': source, 'Output Index': 0,
            'Flags': ['Uses Default'] if source == -1 else []}

def edit_sequence(raw, name):
    if hashlib.sha256(raw).hexdigest() != ORIGINAL[name]:
        raise ValueError(f'Unsupported original sequence: {name}')
    document = json.loads(AINB.from_binary(raw).to_json())
    nodes = document['Nodes']
    if name == 'BeforeTitle.module':
        terrain = action(nodes, 'SeqExecuteWaitCreateTerrainSystem')['Node Index']
        # Keep initialization and the new-game path. Remove the title backdrop and its presentation waits.
        nodes[0]['Plugs']['Child'] = list(map(child, [17, 4, terrain, 11, 9]))
        for source, drop in [(11, 12), (21, 19), (22, 23)]:
            nodes[source]['Plugs']['Child'].remove(child(drop))
    else:
        wait = action(nodes, 'SeqExecuteWaitCaptionMgrStable')
        caption = action(nodes, 'SeqQueryGetNonStructGameDataStruct', True)
        store = action(nodes, 'SeqOneShotSetGameDataInt')
        latest = action(nodes, 'SeqQueryGetLatestSaveIndex', True)
        ci, si, li = (n['Node Index'] for n in (caption, store, latest))
        caption['Properties']['Bool'] = [prop('OutputOnlyOnEnter', False)]
        caption['Parameters'] = {'Inputs': {'Int': [input_arg('GameDataIndex', -1)],
                                            'String': [input_arg('GameDataFullName', 'CaptionData')]},
                                 'Outputs': {'Pointer': [{'Name': 'Value', 'Classname': 'const void', 'Is Output': True}]}}
        caption['Plugs']['Generic'] = [{'Name': 'Value', 'Node Index': si}]
        latest['Properties']['Bool'] = [prop('OutputOnlyOnEnter', False)]
        latest['Parameters']['Outputs']['Int'] = [{'Name': 'SaveFileIndex', 'Is Output': True}]
        store['Queries'] = [li, ci]
        store['Properties']['Bool'] = [prop('ExecuteEveryFrame', False)]
        store['Parameters']['Inputs'] = {
            'Int': [input_arg('GameDataIndex', -1), input_arg('Value', 0, li)],
            'String': [input_arg('GameDataName', 'SelectedSavePathIndex')],
            'Pointer': [dict(input_arg('ParentStruct', None, ci), Classname='const void')]}
        store['Plugs']['Int'] = [{'Name': 'Value', 'Node Index': li}]
        nodes[3]['Plugs'] = {'Child': list(map(child, [39, wait['Node Index'], si])),
                             'Transition': [{'Node Index': 44, 'Transition Type': 1, 'Update Post Calc': False}]}
        nodes[11]['Properties']['Int'][0]['Default Value'] = 0
    data = AINB.from_dict(document).to_binary()
    if json.loads(AINB.from_binary(data).to_json()) != document:
        raise ValueError(f'Sequence round-trip failed: {name}')
    return data

def prepare(romfs, output):
    entries = {e['path']: e for e in json.loads((romfs / 'index.json').read_bytes())['files']}
    prepared = {}
    with (romfs / 'romfs.bin').open('rb') as image:
        for name in ORIGINAL:
            rel = f'Sequence/{name}.ainb'
            entry = entries[rel]
            image.seek(entry['offset'])
            prepared[rel] = edit_sequence(image.read(entry['size']), name)
    # The reader accepts only a complete set matching all three hashes. Replace individual files atomically.
    (output / 'Sequence').mkdir(parents=True, exist_ok=True)
    for rel, data in prepared.items():
        dest = output / rel
        with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as out:
            path = Path(out.name)
            try:
                out.write(data)
                out.close()
                os.replace(path, dest)
            finally:
                path.unlink(missing_ok=True)
        print(rel, hashlib.sha256(data).hexdigest())

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--romfs', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    prepare(args.romfs, args.out)
