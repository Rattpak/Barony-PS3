"""Independent checks of the formats consumed by the v5.0.2 readers."""

import re
import struct
from pathlib import Path


class Mismatch(ValueError):
    def __init__(self, record, expected, observed):
        self.detail = dict(record=record, expected=expected, observed=observed)
        super().__init__(self.detail)


def require(condition, record, expected, observed):
    if not condition:
        raise Mismatch(record, expected, observed)


def text(data):
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError as e:
        raise Mismatch(f"byte {e.start}", "UTF-8", "invalid encoding") from e


def literal_language_ids(src):
    """Collect direct lookup IDs. Old menu code inside #if 0 includes retired IDs."""
    ids = set()
    for path in sorted(src.rglob("*.cpp")):
        code = path.read_bytes()
        if b"Language::get(" not in code or path.name == "editor.cpp":
            continue
        skip = 0
        for line in re.sub(rb"/\*.*?\*/|//[^\n]*", b"", code, flags=re.S).splitlines():
            if skip:
                if re.match(rb"\s*#\s*if", line):
                    skip += 1
                elif re.match(rb"\s*#\s*endif", line):
                    skip -= 1
            elif re.fullmatch(rb"\s*#\s*if\s+0\s*", line):
                skip = 1
            elif b"Language::get(" in line:
                ids.update(int(i) for i in re.findall(rb"Language::get\(\s*(\d+)\s*\)", line))
    return ids


def source_contract(src: Path):
    """Use canonical IDs, hashes and versions in the checkout as the oracle."""
    def read(path):
        return (src / path).read_text(encoding="utf-8", errors="replace")

    def number(data, key):
        match = re.search(rf"\b{key}\s*=\s*(\d+)\s*;", data)
        require(match, key, "numeric constant", "not found")
        return int(match[1])

    files = read("files.cpp")
    shared = read("entity_shared.cpp")
    game = read("game.hpp")
    version = re.search(r'VERSION\[\]\s*=\s*"([^"]+)"', game)
    require(version, "VERSION", "string constant", "not found")
    require(version[1] == "v5.0.2", "reader contract", "v5.0.2", version[1])
    maps = {key: int(val) for key, val in re.findall(
        r'\{\s*"([^"]+\.lmp)"\s*,\s*(-?\d+)\s*\}', files)}
    formats = src / "engine" / "asset_io.hpp"
    signatures = formats.read_text(encoding="utf-8") if formats.exists() else files
    versions = {int(a + b) for a, b in re.findall(r'BARONY LMPV(\d)\.(\d)"', signatures)}
    sprite_types = {}
    pending = []
    switch = shared.partition("int checkSpriteType(")[2].partition("default:")[0]
    for sprite, kind in re.findall(r"case (\d+):|return (\d+);", switch):
        if sprite:
            pending.append(int(sprite))
        else:
            sprite_types.update(dict.fromkeys(pending, int(kind)))
            pending.clear()
    names = shared.partition("char itemNameStrings[")[2].partition("};")[0]
    item_names = re.findall(r'"([^"]+)"', names)[2:]  # skip NULL and random_item
    orders = {}
    for path, symbol in (("maps/levels.txt", "officialLevelsTxtOrder"),
                         ("maps/secretlevels.txt", "officialSecretlevelsTxtOrder")):
        vector = files.partition(symbol)[2].partition("};")[0]
        orders[path] = re.findall(r'"([^"]+)"', vector)
        require(orders[path], symbol, "canonical progression", "missing table")
    enum = read("items.hpp").partition("typedef enum ItemType")[2].partition("ITEM_ENUM_MAX")[0]
    item_count = len(re.findall(r"^\s*\w+\s*,", enum, re.M))
    require(len(item_names) == item_count > 0, "itemNameStrings", item_count, len(item_names))
    require(set(sprite_types.values()) == set(range(1, 34)), "checkSpriteType",
            "types 1 through 33", sorted(set(sprite_types.values())))
    require(maps and versions, "loadMap", "mapHashes and LMP versions", "missing table")
    return dict(version=version[1], maps=maps, versions=versions, sprites=sprite_types, orders=orders,
                item_names=item_names, item_hash=number(read("mod_tools.cpp"), "kItemsJsonHash"),
                num_spells=number(read("magic/magic.hpp"), "NUM_SPELLS"),
                num_classes=number(game, "NUMCLASSES"), language_ids=literal_language_ids(src))


def list_entries(data):
    """init.cpp and init_audio.cpp use gets2(name, 128), including CR/LF."""
    require(data, "list", "at least one entry", 0)
    entries = []
    rows = data.split(b"\n")
    for i, raw in enumerate(rows):
        if not raw and i == len(rows) - 1:
            break  # FilePC::eof() uses the current position, unlike stdio.
        name = raw.removesuffix(b"\r")
        length = len(raw) + (i + 1 < len(rows))
        require(0 < len(name) and length < 128 and not re.search(rb"[\x00-\x1f]", name),
                f"id {i}", "nonempty path fitting gets2(128)", f"{length} bytes")
        entries.append(text(name))
    return entries


def level_entries(data, canonical=None):
    """getLinesFromDataFile drops empty lines. gen uses a named map + submaps."""
    records = []
    for line in text(data).splitlines():
        if not line:
            continue
        rec = f"level {len(records)}"
        kind, _, value = line.partition(" ")
        require(kind in ("map:", "gen:") and value and len(value.encode()) < 1024,
                rec, "map: or gen: followed by map name", "invalid directive")
        if kind == "gen:":
            value, *args = value.split(" ")
            while args:
                token = args.pop(0)
                if token == "noexit":
                    continue
                require(token in ("secret%:", "darkmap%:", "minotaur%:") and args and
                        args[0].isascii() and args[0].isdigit() and
                        len(args[0]) <= 3 and 0 <= int(args.pop(0)) <= 100,
                        rec, "generation option with percentage 0..100", "invalid option")
        require(value and value == value.strip(), rec, "map name", "empty or padded")
        if canonical is not None:
            expected = canonical[len(records)] if len(records) < len(canonical) else "<end>"
            require(len(records) < len(canonical) and value == expected, rec, expected, value)
        records.append((kind, value.removesuffix(".lmp")))
    if canonical is not None and len(records) < len(canonical):
        raise Mismatch(f"level {len(records)}", canonical[len(records)], "<end>")
    require(records, "levels", "at least one level", 0)
    return records


def language_ids(data):
    """Language::loadLanguage uses '#' to terminate a possibly multiline entry."""
    text(data)
    ids = set()
    pos = 0
    while pos < len(data):
        skip = data[pos] in b"#\r\n"
        end = data.find(b"\n" if skip else b"#", pos)
        if end < 0 and skip:
            end = len(data)
        require(end >= pos and (skip or end < len(data) - 1), f"byte {pos}",
                "# terminator before EOF", "EOF")
        require(end - pos < 1024, f"byte {pos}", "record < 1024 bytes", end - pos)
        if not skip:
            m = re.match(rb"([1-9][0-9]{0,9})[ \r\n\t]", data[pos:end])
            require(m and int(m[1]) <= 0x7fffffff, f"byte {pos}", "positive integer ID", "malformed")
            key = int(m[1])
            require(key not in ids, f"byte {pos}", "unique ID", key)
            ids.add(key)
        pos = end + 1
    require(ids, "language", "at least one ID", 0)
    return ids


def voxel(data):
    require(not data.startswith(b"VOX "), "header", "Slab VOX", "MagicaVoxel")
    require(len(data) >= 12, "header", 12, len(data))
    dims = struct.unpack_from("<iii", data)
    volume = dims[0] * dims[1] * dims[2]
    require(min(dims) > 0 and volume <= 0x7fffffff, "dimensions",
            "positive dimensions and signed 32-bit volume", dims)
    size = 12 + volume + 256 * 3
    require(len(data) == size, "voxel and palette bytes", size, len(data))
    return dims


def entity_words(v, sprite, kind):
    """Count 32-bit payload words before x,y (src/files.cpp loadMap).

    sex_t is one word, names are 128 bytes, real_t yaw takes two words.
    """
    if v == 1:
        return 0
    sizes = (
        0, 1 + 32 + 25 + (112 if v >= 22 else 96) + 32,
        4 + (v >= 29), 5 + (v >= 22), 6 + (v >= 29), 5, 1, 3 if v >= 24 else 0,
        5, 3, 4 if v >= 28 else 1, 5, 0 if sprite == 60 and v < 25 else 1,
        3 if v < 25 else 57 + (v >= 32), 5, 7 + (v >= 30), 60, 5 + (v >= 29),
        14, 3 if v >= 25 else 0, 16, 3 if v >= 26 else 0, int(v >= 26), int(v >= 26),
        2, 4 if v >= 27 else 2, 2, 11, 6, int(v >= 29), 6 if v >= 31 else 3, 2, 4, 1,
    )
    return sizes[kind]


def level_map(data, source, num_tiles, num_sprites):
    if data.startswith(b"BARONY LMPV"):
        m = re.match(rb"BARONY LMPV(\d)\.(\d)", data)
        version = int(m[1] + m[2]) if m else 0
        require(version in source["versions"], "header", sorted(source["versions"]), version)
        offset = 14
    else:
        require(data.startswith(b"BARONY"), "header", "BARONY", "invalid signature")
        version, offset = 1, 6
    offset += 64  # fixed name and author fields
    require(offset + 8 <= len(data), "dimensions", offset + 8, len(data))
    width, height = struct.unpack_from("<II", data, offset)
    count = width * height * 3  # MAPLAYERS
    require(0 < width <= 2000 and 0 < height <= 2000, "map dimensions",
            "both axes in the editor range 1..2000", [width, height])
    offset += 8 + (4 if version >= 21 else 0) + (64 if version >= 23 else 0)
    end = offset + count * 4
    require(end + 4 <= len(data), "tile array and entity count", end + 4, len(data))
    checksum = width + height
    for i, (tile,) in enumerate(struct.iter_unpack("<i", memoryview(data)[offset:end])):
        require(0 <= tile < num_tiles, f"tile {i}", f"0..{num_tiles - 1}", tile)
        checksum += tile
    entities, = struct.unpack_from("<I", data, end)
    offset = end + 4
    require(entities * 12 <= len(data) - offset, "entity count",
            f"at most {(len(data) - offset) // 12}", entities)
    for i in range(entities):
        require(offset + 4 <= len(data), f"entity {i}", offset + 4, len(data))
        sprite, = struct.unpack_from("<i", data, offset)
        require(0 <= sprite < num_sprites, f"entity {i} sprite", f"0..{num_sprites - 1}", sprite)
        checksum += sprite * i
        words = entity_words(version, sprite, source["sprites"].get(sprite, 0))
        offset += 12 + words * 4
        require(offset <= len(data), f"entity {i} payload and location", offset, len(data))
    require(offset == len(data), "map size", offset, len(data))
    return version, entities, (checksum + 2**31) % 2**32 - 2**31
