#!/usr/bin/env python3
"""Produce discovery candidates for every TorrentShopNX ports-collection row.

This does not infer a verified installed program from a game name. The updater
must authenticate the original release and compare the actual installed NRO.
"""
import argparse
import collections
import json
import pathlib
import re


def repo_from_url(url):
    match = re.match(r'^https://github\.com/([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)(?:/|$)', url or '', re.I)
    return match.group(1).removesuffix('.git') if match else ''


def words(text):
    return ' '.join(re.findall('[a-z0-9]+', (text or '').casefold()))


def key(text):
    return words(text).replace(' ', '')


def title_candidates(title):
    title = title.split('[')[0].strip()
    core = re.split(r'\s*\((?:port|homebrew|native port|native unofficial port|unofficial native|хоумбрю|порт)\b', title, flags=re.I)[0].strip()
    aliases = [title, core, *re.split(r'\s+[+/]\s+', core)]
    for match in re.finditer(r'\((?:port|homebrew|native port|хоумбрю|порт)\s+([^)]*)\)', title, re.I):
        aliases.extend(re.split(r'[,/]', match.group(1)))
    return sorted({key(alias) for alias in aliases if key(alias)})


def collection_entry(entry):
    title, format_, genre = (str(entry.get(field) or '').lower() for field in ('title','image_format','genre'))
    return ('nro' in format_ or '[nro]' in title) and (any(tag in genre for tag in ('homebrew','хомбрю','хоумбрю')) or
        (not genre and any(tag in title for tag in ('[homebrew]','[хомбрю]','[хоумбрю]'))))


def index_sources(paths):
    all_sources = []
    for path in paths:
        data = json.loads(path.read_text(encoding='utf-8-sig'))
        for game in data.get('packages', data.get('games', [])):
            for record in game.get('ports', [game]):
                repo = repo_from_url(record.get('url'))
                if not repo:
                    continue
                all_sources.append({'repo': repo, 'title': game.get('title',''), 'source': path.name,
                    'marker': record.get('marker') or record.get('binary') or '',
                    'asset': record.get('asset') or record.get('asset_hint') or '',
                    'name': record.get('name') or ''})
    return all_sources


def build(ports, sources, explicit):
    exact = collections.defaultdict(list)
    for source in sources:
        for alias in (source['title'],source['repo'].split('/')[-1],source['name']):
            if key(alias): exact[key(alias)].append(source)
    result = []
    for entry in ports:
        title = entry['title']
        candidates = [dict(source,evidence='exact title or explicitly labelled alias') for alias in title_candidates(title) for source in exact[alias]]
        # Whole source titles in a bundle's displayed title are discovery hints.
        # They must not be used to claim an installed program is that project.
        if not candidates:
            displayed = ' '+words(title.split('[')[0])+' '
            candidates = [dict(source,evidence='named title component') for source in sources
                if len(words(source['title'])) >= 6 and (' '+words(source['title'])+' ') in displayed]
        candidates += explicit.get(str(entry['topic_id']),[])
        seen = {}
        for candidate in candidates:
            repo = candidate['repo'].lower()
            if repo not in seen or candidate.get('evidence') == 'reviewed upstream':
                seen[repo] = candidate
        result.append({'topic_id':str(entry['topic_id']),'title':title,'version':entry.get('version') or '',
            'state':'discovery_candidates' if seen else 'no_index_match', 'candidates':list(seen.values())})
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--catalog',type=pathlib.Path,required=True)
    parser.add_argument('--source',type=pathlib.Path,action='append',required=True)
    parser.add_argument('--explicit',type=pathlib.Path)
    parser.add_argument('--output',type=pathlib.Path,required=True)
    parser.add_argument('--prefiltered',action='store_true',help='Input is already the ports collection')
    args=parser.parse_args()
    catalog=json.loads(args.catalog.read_text(encoding='utf-8-sig'))
    ports=catalog if args.prefiltered else [entry for entry in catalog if collection_entry(entry)]
    explicit=json.loads(args.explicit.read_text(encoding='utf-8-sig')) if args.explicit else {}
    result=build(ports,index_sources(args.source),explicit)
    assert len({entry['topic_id'] for entry in result}) == len(result), 'duplicate topic ID'
    counts=collections.Counter(entry['state'] for entry in result)
    args.output.write_text(json.dumps({'schema_version':1,'catalog_entries':len(result),'states':dict(counts),'entries':result},ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(dict(counts), 'total',len(result))

if __name__ == '__main__': main()
