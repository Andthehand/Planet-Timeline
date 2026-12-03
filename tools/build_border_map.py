"""Build the border texture and align the region IDs with the territorial outline.

Requires NumPy, Pillow, PyShp and SciPy. Use Natural Earth's 1:10m Admin 0
land and disputed boundaries, Admin 1 lines, and Admin 0 disputed areas.
The existing region ID PNG is updated using its companion names file.
"""

import argparse
import math
from pathlib import Path

import numpy as np
import shapefile
from PIL import Image, ImageDraw
from scipy.ndimage import binary_dilation, distance_transform_edt


WIDTH = 8192
HEIGHT = WIDTH // 2
TILE = 512
SUPERSAMPLE = 4
DISTANCE_RANGE = 24
PADDING = DISTANCE_RANGE + 2

# Natural Earth IDs for the inland line of control and a coastal subdivision stub.
WESTERN_SAHARA_LINE_OF_CONTROL = 1746705351
WESTERN_SAHARA_SUBDIVISION_STUB = 1746710795


def read_shapes(path, include):
    with shapefile.Reader(str(path)) as source:
        for entry in source.iterShapeRecords():
            if entry.shape.shapeType != shapefile.NULL and include(entry.record):
                yield entry.shape


def shape_parts(shape):
    points = shape.points
    for start, end in zip(shape.parts, (*shape.parts[1:], len(points))):
        yield points[start:end]


def read_segments(shapes):
    for shape in shapes:
        if shape.shapeType not in (shapefile.POLYLINE, shapefile.POLYLINEZ, shapefile.POLYLINEM):
            raise ValueError(f"Unsupported line shape type {shape.shapeType}")
        for points in shape_parts(shape):
            for (lon0, lat0), (lon1, lat1) in zip(points, points[1:]):
                x0 = (lon0 + 180) / 360 * WIDTH
                x1 = x0 + ((lon1 - lon0 + 180) % 360 - 180) / 360 * WIDTH
                y0 = (90 - lat0) / 180 * HEIGHT
                y1 = (90 - lat1) / 180 * HEIGHT
                # Include the wrapped copy when the padded tile touches the longitude seam.
                yield x0, y0, x1, y1
                if min(x0, x1) < PADDING:
                    yield x0 + WIDTH, y0, x1 + WIDTH, y1
                if max(x0, x1) >= WIDTH - PADDING:
                    yield x0 - WIDTH, y0, x1 - WIDTH, y1


def distance_channel(shapes):
    tiles = {}
    for x0, y0, x1, y1 in read_segments(shapes):
        left = max(0, math.floor((min(x0, x1) - PADDING) / TILE))
        right = min(WIDTH // TILE - 1, math.floor((max(x0, x1) + PADDING) / TILE))
        top = max(0, math.floor((min(y0, y1) - PADDING) / TILE))
        bottom = min(HEIGHT // TILE - 1, math.floor((max(y0, y1) + PADDING) / TILE))
        for row in range(top, bottom + 1):
            for column in range(left, right + 1):
                tiles.setdefault((column, row), []).append((x0, y0, x1, y1))

    channel = np.full((HEIGHT, WIDTH), 255, dtype=np.uint8)
    side = (TILE + 2 * PADDING) * SUPERSAMPLE
    start = PADDING * SUPERSAMPLE + SUPERSAMPLE // 2 - 1
    stop = start + TILE * SUPERSAMPLE
    for (column, row), segments in tiles.items():
        ox, oy = column * TILE - PADDING, row * TILE - PADDING
        mask = Image.new("1", (side, side), 1)
        draw = ImageDraw.Draw(mask)
        for x0, y0, x1, y1 in segments:
            draw.line(((round((x0 - ox) * SUPERSAMPLE - 0.5), round((y0 - oy) * SUPERSAMPLE - 0.5)),
                       (round((x1 - ox) * SUPERSAMPLE - 0.5), round((y1 - oy) * SUPERSAMPLE - 0.5))),
                      fill=0)
        if mask.getextrema()[0] != 0:
            continue
        distance = distance_transform_edt(np.asarray(mask))
        centers = (distance[start:stop:SUPERSAMPLE, start:stop:SUPERSAMPLE] +
                   distance[start + 1:stop + 1:SUPERSAMPLE, start:stop:SUPERSAMPLE] +
                   distance[start:stop:SUPERSAMPLE, start + 1:stop + 1:SUPERSAMPLE] +
                   distance[start + 1:stop + 1:SUPERSAMPLE, start + 1:stop + 1:SUPERSAMPLE]) * 0.25
        encoded = np.rint(np.minimum(centers / (SUPERSAMPLE * DISTANCE_RANGE), 1.0) * 255)
        channel[row * TILE:(row + 1) * TILE, column * TILE:(column + 1) * TILE] = encoded
    return Image.fromarray(channel)


def update_region_ids(path, names_path, administered_area):
    counts, *names = names_path.read_text(encoding="utf-8").splitlines()
    country_count, _ = map(int, counts.split())
    countries = ["", *names[:country_count]]
    morocco = countries.index("Morocco")
    western_sahara = countries.index("Western Sahara")

    with Image.open(path) as image:
        ids = np.array(image.convert("RGBA"))

    height, width = ids.shape[:2]
    west, south, east, north = administered_area.bbox
    left = math.floor((west + 180) / 360 * width) - 1
    right = math.ceil((east + 180) / 360 * width) + 1
    top = math.floor((90 - north) / 180 * height) - 1
    bottom = math.ceil((90 - south) / 180 * height) + 1
    lon = (np.arange(left, right) + 0.5) / width * 360 - 180
    lat = 90 - (np.arange(top, bottom)[:, None] + 0.5) / height * 180
    inside = np.zeros((bottom - top, right - left), dtype=bool)
    # Test pixel centers using the even-odd rule, including any interior rings.
    for part in shape_parts(administered_area):
        for (lon0, lat0), (lon1, lat1) in zip(part, part[1:]):
            if lat0 != lat1:
                crossing = lon0 + (lat - lat0) * (lon1 - lon0) / (lat1 - lat0)
                inside ^= ((lat < lat0) != (lat < lat1)) & (lon < crossing)

    region = ids[top:bottom, left:right]
    moroccan_pixels = (region[..., 0] == morocco % 256) & (region[..., 1] == morocco // 256)
    # The existing IDs can extend one pixel past the vector coast. Keep those
    # land pixels with the territory while respecting the northern boundary.
    territory = binary_dilation(inside, structure=np.ones((3, 3), dtype=bool)) & (lat <= north)
    region[territory & moroccan_pixels] = (western_sahara % 256, western_sahara // 256, 0, 0)
    saharan_pixels = (ids[..., 0] == western_sahara % 256) & (ids[..., 1] == western_sahara // 256)
    ids[saharan_pixels, 2:] = 0
    return Image.fromarray(ids)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("country_lines", type=Path)
    parser.add_argument("subdivision_lines", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--disputed-lines", required=True, type=Path)
    parser.add_argument("--disputed-areas", required=True, type=Path)
    parser.add_argument("--region-ids", required=True, type=Path)
    parser.add_argument("--region-names", required=True, type=Path)
    args = parser.parse_args()

    # Follow Western Sahara's territorial outline. The short land-boundary
    # segment east of the claim line is part of the same northern boundary.
    northern_boundary, = read_shapes(args.disputed_lines, lambda record: record["BRK_A3"] == "B19")
    administered_area, = read_shapes(args.disputed_areas, lambda record: record["BRK_A3"] == "B19")
    land_boundaries = read_shapes(args.country_lines,
                                 lambda record: record["ne_id"] != WESTERN_SAHARA_LINE_OF_CONTROL)
    subdivisions = read_shapes(args.subdivision_lines,
                               lambda record: record["BRK_A3"] not in ("B19", "B28")
                               and record["ne_id"] != WESTERN_SAHARA_SUBDIVISION_STUB)
    regions = update_region_ids(args.region_ids, args.region_names, administered_area)
    borders = Image.merge("LA", (distance_channel((northern_boundary, *land_boundaries)),
                                  distance_channel(subdivisions)))
    borders.save(args.output)
    regions.save(args.region_ids)
