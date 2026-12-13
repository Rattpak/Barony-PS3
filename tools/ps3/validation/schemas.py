"""Structure and numeric-ID checks for initGameDatafiles and related readers."""

import json
import struct

from .readers import Mismatch, require, text


REQUIRED = {
    "items/items.json": {"items": dict, "spells": dict},
    "items/item_tooltips.json": {"default_text_colors": dict, "adjectives": dict,
                                 "templates": dict, "tooltips": dict},
    "lang/item_names.json": {"items": dict, "spell_names": dict},
    "lang/book_names.json": {"book_names": dict},
    "data/achievements.json": {"achievements": dict},
    "data/appraisal_tables.json": {"appraisal_tables": list, "appraisal_times": list},
    "data/banners.json": {"update_banner_img": str, "update_banner_img_highlight": str},
    "data/callout_wheel.json": {"panels": list, "colors": dict, "world_icons": dict},
    "data/charsheet.json": {"hover_text": dict, "level_strings": dict},
    "data/class_descriptions.json": {"descriptions": dict},
    "data/class_hotbars.json": {"classes": dict},
    "data/entity_data.json": {"entities": dict},
    "data/follower_wheel.json": {"panels": list, "panels_alternate": list, "colors": dict},
    "data/HUD_settings.json": {"colors": dict, "hotbar": dict, "hpmpbar": dict,
                               "xpbar": dict, "minimap": dict, "action_prompts": dict},
    "data/keyboard_glyph_config.json": {"glyphs": list, "base_glyph_folder": str},
    "data/lights.json": {"lights": dict},
    "data/monster_data.json": {"monsters": dict, "base_path": str},
    "data/race_descriptions.json": {"descriptions": dict},
    "data/seed_names.json": {"prefixes": list, "suffixes": list},
    "data/shop_consumables.json": {"store_types": dict},
    "data/skillsheet_entries.json": {"skills": list, "colors": dict},
    "data/skillsheet_leadership_entries.json": {"leadership_allies_base": dict,
                                               "leadership_allies_legendary": dict},
    "data/status_effects.json": {"colors": dict, "effects": dict, "sustained_effects": dict},
    "data/tiles.json": {"tile_texture_size": int},
    "data/tutorial_strings.json": {"levels": dict, "window_title": str},
    "data/compendium/monsters.json": {"monsters": dict, "unique_tags": dict},
    "data/compendium/world.json": {"world": dict},
    "data/compendium/codex.json": {"codex": dict},
    "data/compendium/comp_items.json": {"items": dict},
    "data/compendium/comp_magic.json": {"items": dict},
    "data/compendium/events.json": {"tags": list, "custom_tags": dict},
    "data/compendium/events_text.json": {"tags": list, "custom_tags": dict},
}
for category in ("achievements", "codex", "items", "magic", "monsters", "world"):
    REQUIRED[f"lang/compendium_lang/contents_{category}.json"] = {
        "contents": list, "contents_alphabetical": list}
    if category != "achievements":
        REQUIRED[f"lang/compendium_lang/lang_{category}.json"] = {}

LIMITS = {"items/items.json": 600000, "items/item_tooltips.json": 1 << 20,
          "lang/item_names.json": 1 << 17, "lang/book_names.json": 1 << 13}


def fields(obj, spec, record):
    require(type(obj) is dict, record, "object", type(obj).__name__)
    for key, kind in spec.items():
        value = obj.get(key)
        require(type(value) is kind, f"{record}.{key}", kind.__name__, type(value).__name__)
        if kind is int:
            require(-2**31 <= value < 2**31, f"{record}.{key}", "int32", value)


def parse_json(path, data):
    if path in LIMITS:
        require(len(data) < LIMITS[path], "file size", f"< {LIMITS[path]}", len(data))
    # RapidJSON's operator[] returns the first matching member. One shipping
    # spell repeats drop_table. Last-wins JSON changes kItemsJsonHash.
    def first_members(pairs):
        result = {}
        for key, value in pairs:
            result.setdefault(key, value)
        return result

    try:
        obj = json.loads(text(data), object_pairs_hook=first_members, parse_constant=invalid_number)
    except json.JSONDecodeError as e:
        raise Mismatch(f"line {e.lineno} column {e.colno}", "valid JSON", e.msg) from e
    fields(obj, REQUIRED.get(path, {}), "root")
    require(obj, "root", "nonempty object", "empty object")
    if path.startswith("lang/compendium_lang/lang_"):
        for i, value in enumerate(obj.values()):
            fields(value, {}, f"entry {i}")
    elif path not in ("data/achievements.json", "books/ignored_books.json"):
        fields(obj, {"version": int}, "root")
        allowed = [1, 2] if path.endswith("/model_positions.json") else [1]
        require(obj["version"] in allowed, "version", allowed, obj["version"])
    for prefix, spec in (
        ("data/story/", {"press_a_to_advance": bool, "text": list, "images": list}),
        ("data/scripts/", {"default_attributes": dict, "script_entries": dict}),
        ("data/statues/", {"statue_id": int, "limbs": dict}),
        ("data/custom-monsters/", {"stats": dict, "equipped_items": dict}),
        ("models/", {"items": list}),
        ("books/ignored_books.json", {"ignored_books": list}),
    ):
        if path.startswith(prefix):
            fields(obj, spec, "root")
    if path.startswith("data/compendium/") and "_models/" in path:
        fields(obj, {"limbs": list, "camera": dict}, "root")
    return obj


def invalid_number(_):
    raise Mismatch("numeric value", "finite number", "NaN or infinity")


def djb2(value):
    total = 5381
    for char in value.encode():
        total = (total * 33 + char) & 0xffffffff
    return total


# Hash order from ItemTooltips_t::readItemsFromFile. Defaults and types are
# significant. RapidJSON first rounds real_t properties to float via GetFloat().
SPELL_PROPERTIES = {
    "mana": 1, "duration": 0, "duration_mult": 1.0, "duration2": 0, "duration2_mult": 1.0,
    "damage": 0, "damage_mult": 1.0, "damage2": 0, "damage2_mult": 1.0, "distance": 0.0,
    "distance_mult": 1.0, "life_time": 0, "life_mult": 1.0, "cast_time": 1.0,
    "cast_time_mult": 1.0, "radius": 0.0, "radius_mult": 0.0, "difficulty": 100,
    "sustain_mana": 0, "sustain_duration": 0, "sustain_mult": 1.0, "drop_table": -1,
}
SCHOOLS = {"sorcery": 7, "mysticism": 6, "thaumaturgy": 4}


def item_hash(obj, source, model_count, check_path):
    shift = total = 0

    def include(value):
        nonlocal total, shift
        total += value << (shift % 32)
        shift += 1

    names = source["item_names"]
    require(len(obj["items"]) == len(names), "NUMITEMS", len(names), len(obj["items"]))
    for i, (key, entry) in enumerate(obj["items"].items()):
        tag = f"item {i}"
        fields(entry, {"item_id": int, "gold_value": int, "item_level": int,
                       "weight_value": int, "item_category": str, "equip_slot": str,
                       "first_person_model_index": int, "third_person_model_index": int,
                       "item_images": list}, tag)
        require(entry["item_id"] == i, tag + ".item_id", i, entry["item_id"])
        require(key == names[i], tag + ".name", names[i], key)
        for field in ("first_person_model_index", "third_person_model_index", "third_person_model_index_short"):
            if field in entry:
                fields(entry, {field: int}, tag)
                require(0 <= entry[field] < model_count, tag + "." + field,
                        f"0..{model_count - 1}", entry[field])
        if "stats" in entry:
            fields(entry, {"stats": dict}, tag)
            fields(entry["stats"], dict.fromkeys(entry["stats"], int), tag + ".stats")
        if "tooltip" in entry:
            fields(entry, {"tooltip": dict}, tag)
            if "type" in entry["tooltip"]:
                fields(entry["tooltip"], {"type": str}, tag + ".tooltip")
        for j, path in enumerate(entry["item_images"]):
            require(type(path) is str and 0 < len(path.encode()) < 64, f"{tag}.image {j}",
                    "path under 64 bytes", "invalid image path")
            check_path(path, f"{tag}.image {j}")
        if "icon_label_path" in entry:
            fields(entry, {"icon_label_path": str}, tag)
            check_path(entry["icon_label_path"], tag + ".icon_label_path")
        for field in ("weight_value", "gold_value", "item_level"):
            include(entry[field])

    spells = {}
    for name, spell in obj["spells"].items():
        fields(spell, {"spell_id": int, "spell_type": str, "spell_name": str,
                       "spellbook_internal_name": str, "magicstaff_internal_name": str,
                       "effect_tags": list}, "spell")
        number = spell["spell_id"]
        require(0 < number < source["num_spells"] and number not in spells, "spell_id",
                f"unique ID in 1..{source['num_spells']-1}", number)
        spells[number] = (name, spell)

    for number, (name, spell) in sorted(spells.items()):
        tag = f"spell {number}"
        include(number)
        strings = [name, spell["spell_type"], *spell["effect_tags"], spell["spellbook_internal_name"],
                   spell["magicstaff_internal_name"], spell.get("foci_internal_name", "")]
        for string in strings:
            require(type(string) is str, tag, "string tag or name", type(string).__name__)
            total += djb2(string)
        for field, default in SPELL_PROPERTIES.items():
            if field == "sustain_duration" and spell.get("sustain_mana", 0) > 0:
                default = max(1, spell.get("duration", 0))
            value = spell.get(field, default)
            if type(default) is float:
                require(type(value) in (int, float) and -42949 < value < 42949,
                        tag + "." + field, "number fitting scaled uint32", "invalid number")
                rounded, = struct.unpack("<f", struct.pack("<f", value))
                include(int(abs(rounded) * 100000))
            else:
                require(type(value) is int and -2**31 < value < 2**31, tag + "." + field,
                        "signed int32 with representable absolute value", type(value).__name__)
                include(abs(value))
        school = spell.get("school", "sorcery")
        require(type(school) is str and school in SCHOOLS, tag + ".school",
                sorted(SCHOOLS), "unknown school")
        include(SCHOOLS[school])
    return total & 0xffffffff


def localized_items(obj, names):
    for i, key in enumerate(names):
        fields(obj["items"].get(key), {"name_identified": str, "name_unidentified": str}, f"item {i}")
    for i, spell in enumerate(obj["spell_names"].values()):
        fields(spell, {"name": str}, f"spell name {i}")
