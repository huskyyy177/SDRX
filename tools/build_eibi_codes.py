"""Build the offline display dictionary from EiBi's README.TXT (not a schedule)."""
import argparse
import json
import re
from pathlib import Path


def convert(text):
    lang, countries, sites = {}, {}, {}
    text = text.split('   I) Language codes.', 1)[1]
    languages, text = text.split('   II) Country codes.', 1)
    areas, text = text.split('   III) Target-area codes.', 1)
    _, stations = text.split('   IV) Transmitter site codes.', 1)
    for line in languages.splitlines():
        if m := re.match(r'^   (-?[A-Za-z0-9]+)\s{2,}(.+)', line):
            name = re.split(r':|\s+\(|\s{2,}\[', m[2], maxsplit=1)[0].strip()
            lang[m[1]] = name
    for line in areas.splitlines():
        if m := re.match(r'^   ([A-Z]{1,3})\*?\s{2,}(.+)', line):
            countries[m[1]] = m[2].strip().rstrip('*').strip()
    country = None
    for line in stations.splitlines():
        if m := re.match(r'^   ([A-Z0-9]{1,3}):\s*(.*)', line):
            country, detail = m.groups()
        elif country and line.startswith('        '):
            detail = line.strip()
        else:
            continue
        # Only accept a site description followed by an identifiable coordinate.
        if m := re.match(r'(?:(\w{1,5})-)?(.+?)\s+\d{1,2}[NS]\d{2}', detail):
            sites[country + '/' + (m[1] or '')] = m[2].strip()
    return {'credit':'EiBi / Eike Bierwirth, README.TXT, sections D.I, II and IV',
            'languages':lang, 'countries':countries, 'sites':sites}


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('readme', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    book = convert(args.readme.read_text(encoding='latin-1'))
    args.output.write_text(json.dumps(book, ensure_ascii=False, sort_keys=True, indent=1) + '\n', encoding='utf-8')
