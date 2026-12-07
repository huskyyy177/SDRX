"""Rebuild SDRX's offline basemap from public-domain Natural Earth cartography.

Usage: python tools/build_basemap.py [path-to-source-cache]. Requires Pillow, pyshp and shapely.
The application reads the generated resources directly and never needs the network.
"""
import json
import sys
import shutil
import struct
from zipfile import ZipFile
from pathlib import Path
from urllib.request import urlopen

import shapefile
from shapely.geometry import LineString
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
CACHE = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build/cartography'
OUT = ROOT / 'qml/maps'
BASE = 'https://raw.githubusercontent.com/nvkelso/natural-earth-vector/v5.1.2/geojson/ne_50m_'


def features(layer):
    path = CACHE / (layer + '.json')
    if not path.is_file():
        with urlopen(BASE + layer + '.geojson', timeout=60) as response:
            path.write_bytes(response.read())
    return json.loads(path.read_bytes())['features']


def main():
    CACHE.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(parents=True, exist_ok=True)
    w, h = 8192, 4096
    sea, land, coast, water, border = range(5)
    image = Image.new('P', (w, h), sea)
    image.putpalette([23, 48, 64, 55, 82, 76, 119, 154, 145,
                      43, 77, 91, 101, 115, 101] + [0] * (768 - 15))
    draw = ImageDraw.Draw(image)

    def pixels(coords):
        return [((lon + 180) * w / 360, (90 - lat) * h / 180) for lon, lat, *_ in coords]

    def geometries(layer):
        for feature in features(layer):
            geom = feature['geometry']
            if geom['type'].startswith('Multi'):
                yield from geom['coordinates']
            else:
                yield geom['coordinates']

    for layer, fill, outline, hole in [('land', land, coast, sea), ('lakes', water, water, land)]:
        for exterior, *interiors in geometries(layer):
            draw.polygon(pixels(exterior), fill=fill, outline=outline)
            for ring in interiors:
                draw.polygon(pixels(ring), fill=hole)
    for layer, colour in [('rivers_lake_centerlines', water), ('admin_0_boundary_lines_land', border)]:
        for line in geometries(layer):
            draw.line(pixels(line), fill=colour)
    image.save(OUT / 'earth.png', optimize=True, bits=4)

    build_relief()
    build_vectors()
    build_places()


def archive(name, remote):
    path = CACHE / name
    if not path.is_file():
        pending = path.with_suffix('.download')
        with urlopen('https://naturalearth.s3.amazonaws.com/' + remote, timeout=90) as src, pending.open('wb') as dst:
            shutil.copyfileobj(src, dst)
        pending.replace(path)
    return path


def build_relief():
    with ZipFile(archive('NE2_50M_SR_W.zip', '50m_raster/NE2_50M_SR_W.zip')) as data:
        with data.open(next(n for n in data.namelist() if n.lower().endswith('.tif'))) as tif:
            with Image.open(tif) as img:
                img.thumbnail((5400, 2700), Image.Resampling.LANCZOS)
                img.convert('RGB').save(OUT / 'relief.jpg', quality=89, optimize=True, subsampling=0)


def build_places():
    places = []
    with shapefile.Reader(str(archive('places10.zip', '5.1.2/10m_cultural/ne_10m_populated_places.zip'))) as reader:
        for row in reader.iterShapeRecords(fields=['SCALERANK', 'NAME', 'POP_MAX', 'NAME_EN', 'NAME_ZH']):
            record = row.record.as_dict()
            lon, lat = row.shape.points[0]
            rank = record['SCALERANK']
            row = [round(lon, 4), round(lat, 4), rank, record['NAME_EN'] or record['NAME'], record['NAME_ZH']]
            places.append((rank, -record['POP_MAX'], row))
    rows = [row for _, _, row in sorted(places)]
    (OUT / 'places.json').write_text(json.dumps(rows, separators=(',', ':'), ensure_ascii=False) + '\n', encoding='utf8')


def build_vectors():
    # Little endian: kind, point count (one byte each), then signed lon/lat pairs in 1e-4 degrees.
    # Short chunks give each path a local bounding box for viewport culling.
    with (OUT / 'chart-lines.bin').open('wb') as dst:
        dst.write(b'SDRG1')

        def write_line(kind, coords):
            if len(coords) < 2:
                return
            points = list(LineString(coords).simplify(0.012, preserve_topology=False).coords)
            for start in range(0, len(points) - 1, 47):
                chunk = points[start:start + 48]
                dst.write(struct.pack('<BB', kind, len(chunk)))
                for lon, lat, *_ in chunk:
                    dst.write(struct.pack('<ii', round(lon * 10000), round(lat * 10000)))

        for kind, layer in enumerate(['rivers_lake_centerlines', 'admin_0_boundary_lines_land']):
            for feature in features(layer):
                geom = feature['geometry']
                for line in geom['coordinates'] if geom['type'] == 'MultiLineString' else [geom['coordinates']]:
                    write_line(kind, line)
        layers = [('admin1.zip', '5.1.1/10m_cultural/ne_10m_admin_1_states_provinces_lines.zip', 'SCALERANK'),
                  ('roads10.zip', '5.1.0/10m_cultural/ne_10m_roads.zip', 'scalerank')]
        for kind, (name, remote, field) in enumerate(layers, start=2):
            with shapefile.Reader(str(archive(name, remote))) as reader:
                for row in reader.iterShapeRecords(fields=[field]):
                    if row.record[0] > (6 if kind == 2 else 7):
                        continue
                    pts = row.shape.points
                    ends = list(row.shape.parts) + [len(pts)]
                    for a, b in zip(ends, ends[1:]):
                        write_line(kind, pts[a:b])


if __name__ == '__main__':
    main()
