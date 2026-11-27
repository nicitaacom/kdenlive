#!/usr/bin/env python3
"""Render paired transition previews from the actual shipped effect templates.

The two simple, contrasting scenes make movement and framing easy to see.
Requires ffmpeg, melt-7 and the native filter repository used by Kdenlive.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
from pathlib import Path
import re
import subprocess
import tempfile
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
NS = '{https://www.kdenlive.org}'


def transition_number(name):
    match = re.match(r'^\s*(\d+)\.(\d+)\b', name)
    return tuple(map(int, match.groups())) if match else None


def paired_groups(groups):
    """Pair exact names first, then uniquely numbered source variants.

    Some catalog halves differ in duration, spelling, or A/B suffix. The
    number is only a fallback when exactly one incoming candidate has it;
    duplicate numbers such as 8.4 must continue to match by their full name.
    """
    incoming = [g for g in groups if g.get('transitionRole') == 'in']
    by_name = {g.findtext(NS + 'name'): g for g in incoming}
    by_number = {}
    for group in incoming:
        number = transition_number(group.findtext(NS + 'name') or '')
        if number is not None:
            by_number.setdefault(number, []).append(group)
    pairs = []
    for outgoing in groups:
        name = outgoing.findtext(NS + 'name') or ''
        if outgoing.get('transitionRole') != 'out' or '(1)' not in name:
            continue
        match = by_name.get(name.replace('(1)', '(2)'))
        candidates = by_number.get(transition_number(name), [])
        if match is None and len(candidates) == 1:
            match = candidates[0]
        if match is not None:
            pairs.append((outgoing, match))
    return pairs


def run(*args, env=None):
    subprocess.run(args, check=True, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def fixture(out_group, in_group, source_a, source_b):
    root = ET.Element('mlt', {'LC_NUMERIC': 'C', 'producer': 'event'})
    ET.SubElement(root, 'profile', {'width': '192', 'height': '108', 'progressive': '1',
        'sample_aspect_num': '1', 'sample_aspect_den': '1', 'display_aspect_num': '16',
        'display_aspect_den': '9', 'frame_rate_num': '30', 'frame_rate_den': '1'})
    def prop(parent, key, value):
        ET.SubElement(parent, 'property', {'name': key}).text = str(value)
    out_frames, in_frames = (int(group.get('transitionFrames')) for group in (out_group, in_group))
    for name, source, group, frames, role in (
        ('outgoing_event', source_a, out_group, out_frames, 'outgoing'),
        ('incoming_event', source_b, in_group, in_frames, 'incoming'),
        ('before', source_a, None, 0, ''), ('after', source_b, None, 0, '')):
        producer = ET.SubElement(root, 'producer', {'id': name})
        prop(producer, 'mlt_service', 'avformat')
        prop(producer, 'resource', source)
        if group is not None:
            for component in group.findall(NS + 'effect'):
                effect = ET.SubElement(producer, 'filter', {'in': '30', 'out': str(29 + frames)})
                prop(effect, 'mlt_service', component.get('id'))
                for item in component.findall(NS + 'property'):
                    prop(effect, item.get('name'), item.text or '')
                for key, value in (('native_event_frames', frames), ('native_nominal_frames', frames),
                                   ('native_event_role', role)):
                    prop(effect, key, value)
    playlist = ET.SubElement(root, 'playlist', {'id': 'event'})
    for name, start, duration in (('before', 24, 6), ('outgoing_event', 30, out_frames),
                                  ('incoming_event', 30, in_frames), ('after', 30 + in_frames, 6)):
        ET.SubElement(playlist, 'entry', {'producer': name, 'in': str(start), 'out': str(start + duration - 1)})
    return ET.ElementTree(root)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mlt-repository', required=True)
    parser.add_argument('--output', type=Path, default=ROOT / 'data/transitions/previews/native')
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--skip-existing', action='store_true')
    args = parser.parse_args()
    groups = list(ET.parse(ROOT / 'data/effects/templates/native_transition_active.xml').getroot())
    pairs = paired_groups(groups)
    args.output.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env['MLT_REPOSITORY'] = args.mlt_repository
    env['OMP_NUM_THREADS'] = '1'
    with tempfile.TemporaryDirectory(prefix='kdenlive-transition-preview-') as folder:
        temp = Path(folder)
        source_a, source_b = temp / 'a.mp4', temp / 'b.mp4'
        # Stylized city and landscape, deliberately different in colour and geometry.
        scenes = (
            'color=c=0x285573:s=192x108:r=30:d=4,drawbox=x=0:y=68:w=192:h=40:color=0x172c44:t=fill,drawbox=x=20:y=29:w=32:h=49:color=0x64b8c7:t=fill,drawbox=x=62:y=42:w=35:h=36:color=0xe8b56d:t=fill,drawbox=x=110:y=19:w=26:h=59:color=0xadcbd0:t=fill,drawbox=x=146:y=38:w=29:h=40:color=0x43869c:t=fill,drawbox=x=25:y=36:w=6:h=8:color=0xf8e3ad:t=fill,drawbox=x=116:y=28:w=7:h=9:color=0xf8e3ad:t=fill',
            'color=c=0x8c6f9c:s=192x108:r=30:d=4,drawbox=x=0:y=72:w=192:h=36:color=0x375c54:t=fill,drawbox=x=0:y=84:w=192:h=24:color=0x253c39:t=fill,drawbox=x=20:y=22:w=28:h=28:color=0xf6d597:t=fill,drawbox=x=60:y=55:w=102:h=26:color=0xc77a6c:t=fill,drawbox=x=72:y=40:w=76:h=20:color=0xe2a37b:t=fill,drawbox=x=82:y=31:w=55:h=14:color=0xf1c48e:t=fill,drawbox=x=92:y=67:w=16:h=14:color=0x42545f:t=fill')
        for source, scene in zip((source_a, source_b), scenes):
            run('ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', scene,
                '-threads', '1', '-c:v', 'libx264', '-preset', 'ultrafast', '-pix_fmt', 'yuv420p', str(source))
        def render(pair):
            out_group, in_group = pair
            name = out_group.findtext(NS + 'name')
            output = args.output / (out_group.get('id') + '.gif')
            if args.skip_existing and output.is_file() and output.stat().st_size:
                return name, 'existing'
            prefix = temp / out_group.get('id')
            xml, video = Path(str(prefix) + '.mlt'), Path(str(prefix) + '.mp4')
            fixture(out_group, in_group, source_a, source_b).write(xml, encoding='utf-8', xml_declaration=True)
            run('melt-7', str(xml), '-consumer', f'avformat:{video}', 'vcodec=libx264', 'preset=ultrafast',
                'threads=1', 'pix_fmt=yuv420p', 'an=1', env=env)
            run('ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-threads', '1', '-i', str(video),
                '-vf', 'fps=15,scale=192:108:flags=lanczos', '-loop', '0', str(output))
            return name, 'rendered'
        errors = []
        with ThreadPoolExecutor(max_workers=max(1, args.jobs)) as executor:
            futures = {executor.submit(render, pair): pair for pair in pairs}
            for future in as_completed(futures):
                try:
                    name, state = future.result()
                    print(f'{state}: {name}', flush=True)
                except Exception as exc:
                    name = futures[future][0].findtext(NS + 'name')
                    errors.append(name)
                    print(f'FAILED: {name}: {exc}', flush=True)
        if errors:
            raise SystemExit(f'{len(errors)} previews failed')
        print(f'Completed {len(pairs)} paired transitions.')


if __name__ == '__main__':
    main()
