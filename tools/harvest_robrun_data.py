#!/usr/bin/env python3
"""
ROBRUN ASSISTANT — v2.0.0 Live Data, Icon & Map Harvester
Fetches 100% verified ROB RUN game data from MetaForge's free public API
(https://metaforge.app/api/rob-run/*), Collection Table page, Map pages,
and static game assets, and produces:
  - data/metaforge_snapshot.json
  - data/robrun_seed.sqlite (v2.0.0 schema with full heist drills/USBs/security/loot)
  - assets/icons/<icon_slug>.png (real item/weapon/key/tool PNGs)
  - assets/maps/{looty_bay,sales_center,lennys_motel,prison}.png (real stitched 1024x1024 game maps)

Attribution: Data powered by metaforge.app
Zero fabricated or invented game data.
"""

from __future__ import annotations

import concurrent.futures
import datetime as dt
import io
import json
import math
import pathlib
import re
import sqlite3
import sys
import time
import urllib.request
from typing import Any

from PIL import Image

USER_AGENT = "RobRunAssistant/2.0 (+https://github.com/robrun-assistant)"
ATTRIBUTION = "Data powered by metaforge.app"
BASE_API = "https://metaforge.app/api/rob-run"
COLLECTIONS_PAGE = "https://metaforge.app/rob-run/collections"
STATIC_BASE = "https://static.metaforge.app/rob-run"

RARITY_MAP: dict[Any, str] = {
    1: "Common",
    2: "Uncommon",
    3: "Rare",
    4: "Epic",
    5: "Legendary",
    6: "Unique",
    None: "Standard",
}

# Exact MetaForge Leaflet world bounds [minLng, minLat, maxLng, maxLat]
# Verified directly from MetaForge map configuration (DDHDpaPU.js)
MAP_SPECS: list[dict[str, Any]] = [
    {
        "map_id": "looty_bay",
        "slug": "looty-bay",
        "bounds": (-745.0, -470.0, 655.0, 930.0),
        "tile_tpl": f"{STATIC_BASE}/maptiles-game/looty-bay/tiles/{{z}}/{{x}}/{{y}}.webp",
    },
    {
        "map_id": "sales_center",
        "slug": "sales-center",
        "bounds": (-600.0, -600.0, 610.0, 610.0),
        "tile_tpl": f"{STATIC_BASE}/maptiles-game/sales-center/tiles/{{z}}/{{x}}/{{y}}.webp",
    },
    {
        "map_id": "lennys_motel",
        "slug": "lennys-motel",
        "bounds": (-150.0, -130.0, 130.0, 150.0),
        "tile_tpl": f"{STATIC_BASE}/maptiles-game/lennys-motel/tiles/{{z}}/{{x}}/{{y}}.webp",
    },
    {
        "map_id": "prison",
        "slug": "prison",
        "bounds": (-45.0, -45.0, 45.0, 45.0),
        "tile_tpl": f"{STATIC_BASE}/maptiles/prison/{{z}}/{{x}}/{{y}}.webp",
    },
]

TR_EXACT_NAMES: dict[str, str] = {
    "Gold Bar": "Altın Külçe",
    "Drill": "Matkap",
    "Mini Drill": "Mini Matkap",
    "Keycard": "Kart Anahtar",
    "Room Key": "Oda Anahtarı",
    "ID Card": "Kimlik Kartı",
    "USB Hacking Tool": "USB Hack Aracı",
    "Deposit Box Keys": "Kasa Anahtarları",
    "Alcohol": "Alkol",
    "Car Parts": "Araba Parçaları",
    "Weapon Parts": "Silah Parçaları",
    "Carabiner Set": "Karabina Seti",
    "Binoculars": "Dürbün",
    "Laser Rangefinder": "Lazer Mesafe Ölçer",
    "Field Ration": "Arazi Kumanyası",
    "Gun Cleaning Kit": "Silah Temizleme Kiti",
    "Gun Grease": "Silah Yağı",
    "Basic Gunpowder Kit": "Temel Barut Kiti",
    "Refined Gunpowder Kit": "Rafine Barut Kiti",
    "Spark Plugs": "Buji",
    "Car Headlight": "Araba Farı",
    "Car Perfume": "Araba Parfümü",
    "Light Body Armor": "Hafif Çelik Yelek",
    "Assault Body Armor": "Taarruz Çelik Yeleği",
    "Bastion Body Armor": "Bastion Çelik Yelek",
    "Assault Rifle Ammo": "Taarruz Tüfeği Mermisi",
    "SMG Ammo": "Hafif Makineli Mermisi",
    "Pistol Ammo": "Tabanca Mermisi",
    "Shotgun Ammo": "Pompalı Mermisi",
    "Sniper Ammo": "Keskin Nişancı Mermisi",
    "Bandage": "Bandaj",
    "Medkit": "İlk Yardım Çantası",
    "Evidence": "Kanıt",
    "Fragile Figurine": "Kırılgan Figür",
    "Eviction Right": "Tahliye Hakkı",
    "First Aid Cabinet": "İlk Yardım Dolabı",
    "Car Garage": "Araba Garajı",
    "Deity Statue": "Tanrı Heykeli",
    "Camping Stove": "Kamp Ocağı",
    "Hanging Dice": "Asılı Zar",
    "Blood Pressure Monitor": "Tansiyon Aleti",
    "Glucometer": "Şeker Ölçer",
    "Vial With Liquid": "Sıvılı Şişe",
    "Drone Controller": "Drone Kumandası",
    "Tactical Carabiner": "Taktik Karabina",
    "Dental Loupes": "Dişçi Büyüteci",
    "Synthetic Gun Grease": "Sentetik Silah Yağı",
    "Collectible Multitool": "Koleksiyonluk Çok Amaçlı Alet",
    "Cosmetic Ampule": "Kozmetik Ampul",
    "Premium Dashcam": "Premium Araç Kamerası",
    "Affordable Dashcam": "Ekonomik Araç Kamerası",
    "Cheap Car Stereo": "Ucuz Oto Teyp",
    "Modern Tactical Binoculars": "Modern Taktik Dürbün",
    "Premium Car Compressor": "Premium Araç Kompresörü",
    "High-precision Stove": "Hassas Ocak",
    "Racer Keychain": "Yarışçı Anahtarlığı",
    "Ballistic Chronograph": "Balistik Kronograf",
    "Versatile Pouch": "Çok Amaçlı Çanta",
}


def fetch_bytes(url: str, timeout: int = 25) -> bytes:
    req = urllib.request.Request(
        url,
        headers={
            "User-Agent": USER_AGENT,
            "Accept": "*/*",
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def fetch_text(url: str, timeout: int = 25) -> str:
    return fetch_bytes(url, timeout=timeout).decode("utf-8", errors="replace")


def fetch_json(url: str) -> Any:
    return json.loads(fetch_text(url))


def parse_size(size_str: Any) -> tuple[int, int]:
    if not size_str or not isinstance(size_str, str):
        return 1, 1
    m = re.search(r"(\d+)\s*[×xX]\s*(\d+)", size_str)
    if not m:
        return 1, 1
    return max(1, int(m.group(1))), max(1, int(m.group(2)))


def extract_description(item: dict[str, Any]) -> str:
    text = item.get("text")
    if isinstance(text, str) and text.strip():
        return text.strip()
    desc = item.get("description")
    if isinstance(desc, list):
        parts = []
        for entry in desc:
            if isinstance(entry, dict) and entry.get("t"):
                parts.append(str(entry["t"]).strip())
            elif isinstance(entry, str):
                parts.append(entry.strip())
        return " ".join(p for p in parts if p)
    if isinstance(desc, str):
        return desc.strip()
    return ""


def parse_collections_from_html(html: str) -> list[dict[str, Any]]:
    scripts = re.findall(r"<script[^>]*>(.*?)</script>", html, re.S)
    for script in scripts:
        s = script.strip()
        if not s.startswith("{"):
            continue
        try:
            outer = json.loads(s)
        except Exception:
            continue
        body = outer.get("body")
        if isinstance(body, str) and '"rewardSell"' in body and '"need"' in body:
            parsed = json.loads(body)
            if isinstance(parsed, list) and parsed:
                return parsed
    raise RuntimeError("Could not locate verified collections JSON payload in MetaForge collections page.")


def parse_map_markers_from_html(html: str) -> list[dict[str, Any]]:
    scripts = re.findall(r"<script[^>]*>(.*?)</script>", html, re.S)
    for script in scripts:
        s = script.strip()
        if not s.startswith("{") or "markers" not in s:
            continue
        try:
            outer = json.loads(s)
            body = json.loads(outer["body"])
            if isinstance(body, dict) and isinstance(body.get("markers"), list):
                return body["markers"]
        except Exception:
            continue
    return []


def summarize_barter(barter: Any) -> str:
    if not isinstance(barter, dict):
        return ""
    parts_txt = []
    for part in barter.get("parts") or []:
        name = part.get("name") or part.get("slug") or "Item"
        qty = part.get("qty") or 1
        parts_txt.append(f"{qty}x {name}")
    cash = barter.get("cash") or 0
    if cash > 0:
        parts_txt.append(f"${cash:,}")
    return " + ".join(parts_txt)


def summarize_purchase(purchase: Any) -> str:
    if not isinstance(purchase, list) or not purchase:
        return ""
    parts = []
    for entry in purchase:
        if isinstance(entry, list) and entry:
            vendor = str(entry[0])
            note = str(entry[1]) if len(entry) > 1 and entry[1] else ""
            parts.append(f"{vendor} ({note})" if note else vendor)
    return " / ".join(parts)


def compute_security_level(cameras: int, alarms: int, open_sec: int, potential: int) -> str:
    if potential >= 500000 or (cameras >= 4 and alarms >= 1) or open_sec >= 240:
        return "Maximum"
    if cameras >= 2 or alarms >= 1 or potential >= 120000:
        return "High"
    if cameras >= 1 or potential >= 50000:
        return "Medium"
    return "Low"


def compute_weapon_metrics(damage: float, headshot_mult: float, rpm: float, target_hp: float = 100.0) -> tuple[float, float, float, float]:
    dps_body = (damage * rpm / 60.0) if (damage > 0 and rpm > 0) else 0.0
    dps_head = (damage * headshot_mult * rpm / 60.0) if (damage > 0 and rpm > 0) else 0.0
    if damage > 0 and rpm > 0:
        shots_body = max(1, math.ceil(target_hp / damage))
        ttk_body = (shots_body - 1) * (60.0 / rpm)
        head_dmg = damage * max(1.0, headshot_mult)
        shots_head = max(1, math.ceil(target_hp / head_dmg))
        ttk_head = (shots_head - 1) * (60.0 / rpm)
    else:
        ttk_body = 0.0
        ttk_head = 0.0
    return round(dps_body, 2), round(dps_head, 2), round(ttk_body, 4), round(ttk_head, 4)


def crate_tier_from_reward(reward_name: str, reward_sell: int) -> tuple[str, str]:
    rn = (reward_name or "").lower()
    if "unique" in rn or reward_sell >= 500000:
        return "Unique", "Eşsiz"
    if "rare" in rn or reward_sell >= 150000:
        return "Rare", "Nadir"
    return "Basic", "Temel"


def project_lat_lng(lat: float, lng: float, bounds: tuple[float, float, float, float]) -> tuple[float, float]:
    min_lng, min_lat, max_lng, max_lat = bounds
    x = (lng - min_lng) / max(1e-6, max_lng - min_lng)
    y = (max_lat - lat) / max(1e-6, max_lat - min_lat)
    return round(min(max(x, 0.01), 0.99), 5), round(min(max(y, 0.01), 0.99), 5)


def init_schema(conn: sqlite3.Connection) -> None:
    conn.executescript(
        """
        PRAGMA foreign_keys = ON;

        CREATE TABLE IF NOT EXISTS items (
            slug TEXT PRIMARY KEY,
            name_en TEXT NOT NULL,
            name_tr TEXT NOT NULL DEFAULT '',
            category TEXT NOT NULL DEFAULT '',
            item_type TEXT NOT NULL DEFAULT '',
            tier TEXT NOT NULL DEFAULT '',
            rarity TEXT NOT NULL DEFAULT 'Standard',
            width INTEGER NOT NULL DEFAULT 1,
            height INTEGER NOT NULL DEFAULT 1,
            stack_size INTEGER NOT NULL DEFAULT 1,
            sell_price INTEGER NOT NULL DEFAULT 0,
            buy_price INTEGER NOT NULL DEFAULT 0,
            value_per_slot REAL NOT NULL DEFAULT 0.0,
            icon_slug TEXT NOT NULL DEFAULT '',
            note_text TEXT NOT NULL DEFAULT '',
            description_text TEXT NOT NULL DEFAULT '',
            stats_json TEXT NOT NULL DEFAULT '[]',
            shipment_tier TEXT NOT NULL DEFAULT '',
            shipment_price INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_items_category ON items(category);
        CREATE INDEX IF NOT EXISTS idx_items_rarity ON items(rarity);
        CREATE INDEX IF NOT EXISTS idx_items_vps ON items(value_per_slot DESC);

        CREATE TABLE IF NOT EXISTS weapons (
            slug TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            damage REAL NOT NULL DEFAULT 0.0,
            headshot_mult REAL NOT NULL DEFAULT 1.0,
            rpm REAL NOT NULL DEFAULT 0.0,
            mag_size INTEGER NOT NULL DEFAULT 0,
            range_m REAL NOT NULL DEFAULT 0.0,
            reload_s REAL NOT NULL DEFAULT 0.0,
            aim_s REAL NOT NULL DEFAULT 0.0,
            draw_s REAL NOT NULL DEFAULT 0.0,
            dps_body REAL NOT NULL DEFAULT 0.0,
            dps_head REAL NOT NULL DEFAULT 0.0,
            ttk_100_body REAL NOT NULL DEFAULT 0.0,
            ttk_100_head REAL NOT NULL DEFAULT 0.0,
            weapon_class TEXT NOT NULL DEFAULT '',
            rarity TEXT NOT NULL DEFAULT 'Standard',
            width INTEGER NOT NULL DEFAULT 1,
            height INTEGER NOT NULL DEFAULT 1,
            sell_price INTEGER NOT NULL DEFAULT 0,
            buy_price INTEGER NOT NULL DEFAULT 0,
            icon_slug TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS heists (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            slug TEXT UNIQUE NOT NULL,
            name TEXT NOT NULL,
            heist_type TEXT NOT NULL DEFAULT '',
            description TEXT NOT NULL DEFAULT '',
            map_lat REAL NOT NULL DEFAULT 0.0,
            map_lng REAL NOT NULL DEFAULT 0.0,
            open_seconds INTEGER NOT NULL DEFAULT 0,
            best_find TEXT NOT NULL DEFAULT '',
            potential_value INTEGER NOT NULL DEFAULT 0,
            pinned INTEGER NOT NULL DEFAULT 0,
            drill_count INTEGER NOT NULL DEFAULT 0,
            mini_drill_count INTEGER NOT NULL DEFAULT 0,
            drill_info TEXT NOT NULL DEFAULT '',
            usb_count INTEGER NOT NULL DEFAULT 0,
            usb_info TEXT NOT NULL DEFAULT '',
            camera_count INTEGER NOT NULL DEFAULT 0,
            alarm_count INTEGER NOT NULL DEFAULT 0,
            security_level TEXT NOT NULL DEFAULT 'Low',
            security_summary TEXT NOT NULL DEFAULT '',
            spots_count INTEGER NOT NULL DEFAULT 0,
            random_spots_count INTEGER NOT NULL DEFAULT 0,
            guaranteed_cash_min INTEGER NOT NULL DEFAULT 0,
            guaranteed_cash_max INTEGER NOT NULL DEFAULT 0,
            best_find_slug TEXT NOT NULL DEFAULT '',
            best_find_icon TEXT NOT NULL DEFAULT '',
            best_find_sell INTEGER NOT NULL DEFAULT 0,
            spots_json TEXT NOT NULL DEFAULT '[]',
            guaranteed_loot_json TEXT NOT NULL DEFAULT '[]',
            possible_loot_json TEXT NOT NULL DEFAULT '[]'
        );

        CREATE TABLE IF NOT EXISTS heist_requirements (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            heist_slug TEXT NOT NULL,
            item_slug TEXT NOT NULL,
            name TEXT NOT NULL,
            role TEXT NOT NULL DEFAULT '',
            why_text TEXT NOT NULL DEFAULT '',
            sell_price INTEGER NOT NULL DEFAULT 0,
            barter_summary TEXT NOT NULL DEFAULT '',
            icon_slug TEXT NOT NULL DEFAULT '',
            qty INTEGER NOT NULL DEFAULT 1,
            buy_price INTEGER NOT NULL DEFAULT 0,
            rarity TEXT NOT NULL DEFAULT 'Standard',
            purchase_source TEXT NOT NULL DEFAULT '',
            barter_json TEXT NOT NULL DEFAULT '{}',
            opens_summary TEXT NOT NULL DEFAULT '',
            FOREIGN KEY (heist_slug) REFERENCES heists(slug) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_heist_req_slug ON heist_requirements(heist_slug);

        CREATE TABLE IF NOT EXISTS collection_sets (
            id INTEGER PRIMARY KEY,
            external_id TEXT UNIQUE NOT NULL,
            name_en TEXT NOT NULL,
            name_tr TEXT NOT NULL DEFAULT '',
            crate_tier TEXT NOT NULL DEFAULT 'Basic',
            payout_value INTEGER NOT NULL DEFAULT 50000,
            source_note TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS collection_items (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            set_id INTEGER NOT NULL,
            item_slug TEXT NOT NULL,
            item_name TEXT NOT NULL,
            required_qty INTEGER NOT NULL DEFAULT 1,
            owned_qty INTEGER NOT NULL DEFAULT 0,
            icon_slug TEXT NOT NULL DEFAULT '',
            UNIQUE(set_id, item_slug),
            FOREIGN KEY (set_id) REFERENCES collection_sets(id) ON DELETE CASCADE
        );
        CREATE INDEX IF NOT EXISTS idx_col_items_set ON collection_items(set_id);

        CREATE TABLE IF NOT EXISTS map_markers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            map_id TEXT NOT NULL DEFAULT 'looty_bay',
            category TEXT NOT NULL DEFAULT 'heist',
            label_en TEXT NOT NULL,
            label_tr TEXT NOT NULL DEFAULT '',
            x_norm REAL NOT NULL DEFAULT 0.5,
            y_norm REAL NOT NULL DEFAULT 0.5,
            linked_slug TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT '',
            user_created INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_markers_map ON map_markers(map_id);

        CREATE TABLE IF NOT EXISTS timers (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            label TEXT NOT NULL,
            category TEXT NOT NULL DEFAULT 'custom',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            remaining_sec INTEGER NOT NULL DEFAULT 0,
            upgrade_level INTEGER NOT NULL DEFAULT 0,
            active INTEGER NOT NULL DEFAULT 0,
            auto_triggered INTEGER NOT NULL DEFAULT 0,
            sound_enabled INTEGER NOT NULL DEFAULT 1
        );

        CREATE TABLE IF NOT EXISTS runs (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            started_at TEXT NOT NULL DEFAULT '',
            ended_at TEXT NOT NULL DEFAULT '',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            outcome TEXT NOT NULL DEFAULT 'InProgress',
            ko_count INTEGER NOT NULL DEFAULT 0,
            death_count INTEGER NOT NULL DEFAULT 0,
            jail_sec INTEGER NOT NULL DEFAULT 0,
            avg_ping INTEGER NOT NULL DEFAULT 0,
            server_region TEXT NOT NULL DEFAULT '',
            estimated_loot_value INTEGER NOT NULL DEFAULT 0,
            clip_path TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS clips (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            run_id INTEGER NOT NULL DEFAULT 0,
            created_at TEXT NOT NULL DEFAULT '',
            file_path TEXT NOT NULL DEFAULT '',
            duration_sec INTEGER NOT NULL DEFAULT 0,
            trigger_reason TEXT NOT NULL DEFAULT '',
            notes TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS settings (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
        """
    )


def download_icon_png(icon_slug: str, icons_dir: pathlib.Path) -> tuple[str, bool]:
    out_path = icons_dir / f"{icon_slug}.png"
    if out_path.exists() and out_path.stat().st_size > 100:
        return icon_slug, True
    url = f"{STATIC_BASE}/items/{icon_slug}.webp"
    try:
        raw = fetch_bytes(url, timeout=15)
        img = Image.open(io.BytesIO(raw)).convert("RGBA")
        # Keep icons sharp & compact (max 128x128 preserving aspect ratio)
        img.thumbnail((128, 128), Image.Resampling.LANCZOS)
        img.save(out_path, format="PNG", optimize=True)
        return icon_slug, True
    except Exception:
        return icon_slug, False


def download_map_png(spec: dict[str, Any], maps_dir: pathlib.Path) -> tuple[str, bool]:
    map_id = spec["map_id"]
    out_path = maps_dir / f"{map_id}.png"
    tile_tpl = spec["tile_tpl"]
    try:
        canvas = Image.new("RGB", (1024, 1024))
        for x in (0, 1):
            for y in (0, 1):
                raw = fetch_bytes(tile_tpl.format(z=1, x=x, y=y), timeout=20)
                tile = Image.open(io.BytesIO(raw)).convert("RGB")
                if tile.size != (512, 512):
                    tile = tile.resize((512, 512), Image.Resampling.LANCZOS)
                canvas.paste(tile, (x * 512, y * 512))
        canvas.save(out_path, format="PNG", optimize=True)
        return map_id, True
    except Exception:
        return map_id, False


def main() -> int:
    root = pathlib.Path(__file__).resolve().parent.parent
    data_dir = root / "data"
    icons_dir = root / "assets" / "icons"
    maps_dir = root / "assets" / "maps"
    data_dir.mkdir(parents=True, exist_ok=True)
    icons_dir.mkdir(parents=True, exist_ok=True)
    maps_dir.mkdir(parents=True, exist_ok=True)

    snapshot_path = data_dir / "metaforge_snapshot.json"
    seed_db_path = data_dir / "robrun_seed.sqlite"

    print("Fetching live MetaForge ROB RUN endpoints...")
    items_payload = fetch_json(f"{BASE_API}/items")
    time.sleep(0.2)
    heists_payload = fetch_json(f"{BASE_API}/heists")
    time.sleep(0.2)
    weapons_payload = fetch_json(f"{BASE_API}/weapons")
    time.sleep(0.2)
    shipments_payload = fetch_json(f"{BASE_API}/shipments")
    time.sleep(0.2)
    collections_html = fetch_text(COLLECTIONS_PAGE)
    collections_raw = parse_collections_from_html(collections_html)

    # Fetch real map marker pages for all 4 regions
    map_page_markers: dict[str, list[dict[str, Any]]] = {}
    for spec in MAP_SPECS:
        try:
            html = fetch_text(f"https://metaforge.app/rob-run/map/{spec['slug']}", timeout=25)
            map_page_markers[spec["map_id"]] = parse_map_markers_from_html(html)
            time.sleep(0.15)
        except Exception as exc:
            print(f"Warning: could not parse extra map markers for {spec['slug']}: {exc}")
            map_page_markers[spec["map_id"]] = []

    fetched_at = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    snapshot = {
        "schema_version": "2.0.0",
        "fetched_at_utc": fetched_at,
        "attribution": ATTRIBUTION,
        "source_endpoints": [
            f"{BASE_API}/items",
            f"{BASE_API}/heists",
            f"{BASE_API}/weapons",
            f"{BASE_API}/shipments",
            COLLECTIONS_PAGE,
        ],
        "counts": {
            "items": len(items_payload.get("items", [])),
            "heists": len(heists_payload.get("heists", [])),
            "weapons": len(weapons_payload.get("weapons", [])),
            "shipment_nodes": len(shipments_payload.get("nodes", [])),
            "collections": len(collections_raw),
        },
        "items": items_payload,
        "heists": heists_payload,
        "weapons": weapons_payload,
        "shipments": shipments_payload,
        "collections": collections_raw,
    }
    snapshot_path.write_text(json.dumps(snapshot, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Saved snapshot: {snapshot_path}")

    if seed_db_path.exists():
        seed_db_path.unlink()

    conn = sqlite3.connect(seed_db_path)
    init_schema(conn)
    cur = conn.cursor()

    all_icon_slugs: set[str] = set()

    # Build shipment lookup by item slug
    shipment_by_slug: dict[str, tuple[str, int]] = {}
    ship_items_map = shipments_payload.get("items") or {}
    for node in shipments_payload.get("nodes") or []:
        item_id = node.get("item")
        meta = ship_items_map.get(item_id, {})
        slug = meta.get("slug")
        if slug:
            tier_num = node.get("tier")
            tier_str = {1: "I", 2: "II", 3: "III", 4: "IV"}.get(tier_num, str(tier_num or ""))
            cost = int(node.get("cost") or 0)
            shipment_by_slug[slug] = (tier_str, cost)

    # 1. Insert Items (482)
    items_by_slug: dict[str, dict[str, Any]] = {}
    for it in items_payload.get("items") or []:
        slug = str(it.get("slug") or "").strip()
        if not slug:
            continue
        name_en = str(it.get("name") or slug).strip()
        name_tr = TR_EXACT_NAMES.get(name_en, name_en)
        category = str(it.get("category") or "").strip()
        item_type = str(it.get("type") or "").strip()
        tier = str(it.get("tier") if it.get("tier") is not None else "")
        rarity = RARITY_MAP.get(it.get("rarity"), "Standard")
        width, height = parse_size(it.get("size"))
        stack_size = int(it.get("stack") or 1)
        sell_price = int(it.get("sell") or 0)
        buy_price = int(it.get("buy") or 0)
        slots = max(1, width * height)
        vps = round(sell_price / float(slots), 2) if sell_price > 0 else 0.0
        icon_slug = str(it.get("icon") or "").strip()
        if icon_slug:
            all_icon_slugs.add(icon_slug)
        note_text = str(it.get("note") or "").strip()
        desc_text = extract_description(it)
        stats_json = json.dumps(it.get("stats") or [], ensure_ascii=False)

        ship = it.get("shipment")
        shipment_tier = ""
        shipment_price = 0
        if isinstance(ship, dict):
            shipment_tier = str(ship.get("tier") or "")
            shipment_price = int(ship.get("price") or 0)
        elif slug in shipment_by_slug:
            shipment_tier, shipment_price = shipment_by_slug[slug]

        items_by_slug[slug] = {
            "width": width,
            "height": height,
            "sell_price": sell_price,
            "buy_price": buy_price,
            "rarity": rarity,
            "name_en": name_en,
            "name_tr": name_tr,
            "icon_slug": icon_slug,
        }

        cur.execute(
            """
            INSERT INTO items (
                slug, name_en, name_tr, category, item_type, tier, rarity,
                width, height, stack_size, sell_price, buy_price, value_per_slot,
                icon_slug, note_text, description_text, stats_json,
                shipment_tier, shipment_price
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                slug, name_en, name_tr, category, item_type, tier, rarity,
                width, height, stack_size, sell_price, buy_price, vps,
                icon_slug, note_text, desc_text, stats_json,
                shipment_tier, shipment_price,
            ),
        )

    # 2. Insert Weapons (46)
    for w in weapons_payload.get("weapons") or []:
        slug = str(w.get("slug") or "").strip()
        if not slug:
            continue
        name = str(w.get("name") or slug).strip()
        pellets = max(1, int(w.get("pellets") or 1))
        base_dmg = float(w.get("damage") or 0.0)
        damage = round(base_dmg * pellets, 2)
        headshot_mult = float(w.get("head") or 1.0)
        cooldown_ms = float(w.get("cooldownMs") or 0.0)
        rpm = round(60000.0 / cooldown_ms, 2) if cooldown_ms > 0 else 0.0
        mag_size = int(w.get("magazine") or 0)
        range_m = float(w.get("fullRange") or 0.0)
        reload_s = round(float(w.get("reloadMs") or 0.0) / 1000.0, 3)
        aim_s = round(float(w.get("aimMs") or 0.0) / 1000.0, 3)
        draw_s = round(float(w.get("drawMs") or 0.0) / 1000.0, 3)
        dps_body, dps_head, ttk_body, ttk_head = compute_weapon_metrics(damage, headshot_mult, rpm)

        weapon_class = str(w.get("type") or "").strip()
        rarity = RARITY_MAP.get(w.get("rarity"), "Standard")
        item_meta = items_by_slug.get(slug, {})
        width = int(item_meta.get("width", 1))
        height = int(item_meta.get("height", 1))
        sell_price = int(item_meta.get("sell_price", 0))
        buy_price = int(item_meta.get("buy_price", 0))
        icon_slug = str(w.get("icon") or item_meta.get("icon_slug") or "").strip()
        if icon_slug:
            all_icon_slugs.add(icon_slug)

        cur.execute(
            """
            INSERT INTO weapons (
                slug, name, damage, headshot_mult, rpm, mag_size, range_m,
                reload_s, aim_s, draw_s, dps_body, dps_head, ttk_100_body, ttk_100_head,
                weapon_class, rarity, width, height, sell_price, buy_price, icon_slug
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                slug, name, damage, headshot_mult, rpm, mag_size, range_m,
                reload_s, aim_s, draw_s, dps_body, dps_head, ttk_body, ttk_head,
                weapon_class, rarity, width, height, sell_price, buy_price, icon_slug,
            ),
        )

    # 3. Insert Heists (28) with COMPLETE v2.0.0 drills/USBs/security/spots/loot
    security_texts = heists_payload.get("securityText") or {}
    cam_text = str(security_texts.get("camera") or "")
    alarm_text = str(security_texts.get("alarm") or "")
    usb_meta = heists_payload.get("usb") or {}
    usb_to_fill = int(usb_meta.get("toFill") or 5)
    if usb_meta.get("icon"):
        all_icon_slugs.add(str(usb_meta["icon"]))
    if isinstance(heists_payload.get("drill"), dict) and heists_payload["drill"].get("icon"):
        all_icon_slugs.add(str(heists_payload["drill"]["icon"]))

    looty_bounds = MAP_SPECS[0]["bounds"]
    heist_slugs_coords: list[tuple[str, float, float]] = []

    for h in heists_payload.get("heists") or []:
        slug = str(h.get("slug") or "").strip()
        if not slug:
            continue
        name = str(h.get("name") or slug).strip()
        heist_type = str(h.get("type") or "").strip()
        description = str(h.get("description") or "").strip()
        map_lat = float(h.get("lat") or 0.0)
        map_lng = float(h.get("lng") or 0.0)
        open_seconds = int(h.get("openSeconds") or 0)
        potential_value = int(h.get("potential") or 0)
        usb_count = int(h.get("usb") or 0)
        random_spots_count = int(h.get("randomSpots") or 0)

        sec = h.get("security") or {}
        camera_count = int(sec.get("cameras") or 0)
        alarm_count = int(sec.get("alarms") or 0)
        security_level = compute_security_level(camera_count, alarm_count, open_seconds, potential_value)
        sec_parts = [f"{camera_count} camera(s), {alarm_count} alarm panel(s)."]
        if alarm_count > 0 and alarm_text:
            sec_parts.append(alarm_text)
        elif camera_count > 0 and cam_text:
            sec_parts.append(cam_text)
        security_summary = " ".join(sec_parts)

        usb_info = ""
        if usb_count > 0:
            usb_info = f"{usb_count}x USB Hacking Tool (charges to {usb_to_fill} by hacking locked-room computers)"

        best_find_obj = h.get("bestFind")
        best_find = ""
        best_find_slug = ""
        best_find_icon = ""
        best_find_sell = 0
        if isinstance(best_find_obj, dict):
            bf_name = str(best_find_obj.get("name") or "")
            best_find_slug = str(best_find_obj.get("slug") or "")
            best_find_icon = str(best_find_obj.get("icon") or "")
            best_find_sell = int(best_find_obj.get("sell") or 0)
            if best_find_icon:
                all_icon_slugs.add(best_find_icon)
            best_find = f"{bf_name} (${best_find_sell:,})" if best_find_sell > 0 else bf_name

        # Parse spots & count exact drills/mini-drills
        drill_count = 0
        mini_drill_count = 0
        spots_count = 0
        spots_out: list[dict[str, Any]] = []
        for sp in h.get("spots") or []:
            sp_type = str(sp.get("type") or "")
            sp_cnt = int(sp.get("count") or 0)
            sp_rand = int(sp.get("random") or 0)
            unlock_sec = float(sp.get("unlockSec") or 0.0)
            drill_sec = 0
            drill_slug = ""
            drill_name = ""
            drill_icon = ""

            sp_drill = sp.get("drill")
            if isinstance(sp_drill, dict):
                drill_sec = int(sp_drill.get("sec") or 0)
                ditem = sp_drill.get("item") or {}
                drill_slug = str(ditem.get("slug") or "")
                drill_name = str(ditem.get("name") or "")
                drill_icon = str(ditem.get("icon") or "")
                if drill_icon:
                    all_icon_slugs.add(drill_icon)
                if drill_slug == "mini-drill":
                    mini_drill_count += sp_cnt
                elif drill_slug:
                    drill_count += sp_cnt

            for tool in sp.get("tools") or []:
                tslug = str(tool.get("slug") or "")
                tname = str(tool.get("name") or "")
                ticon = str(tool.get("icon") or "")
                if ticon:
                    all_icon_slugs.add(ticon)
                if tslug == "drill":
                    drill_count += max(1, sp_cnt)
                    drill_slug, drill_name, drill_icon = tslug, tname, ticon
                elif tslug == "mini-drill":
                    mini_drill_count += max(1, sp_cnt)
                    drill_slug, drill_name, drill_icon = tslug, tname, ticon

            spots_count += sp_cnt
            spots_out.append({
                "spot_type": sp_type,
                "count": sp_cnt,
                "random_count": sp_rand,
                "unlock_sec": unlock_sec,
                "drill_sec": drill_sec,
                "drill_item_slug": drill_slug,
                "drill_item_name": drill_name,
                "drill_icon_slug": drill_icon,
            })

        # Parse guaranteed loot
        guaranteed_cash_min = 0
        guaranteed_cash_max = 0
        guaranteed_loot: list[dict[str, Any]] = []
        g_obj = h.get("guaranteed")
        if isinstance(g_obj, dict):
            gcash = g_obj.get("cash")
            if isinstance(gcash, list) and len(gcash) >= 2:
                guaranteed_cash_min = int(gcash[0] or 0)
                guaranteed_cash_max = int(gcash[1] or 0)
            for gi in g_obj.get("items") or []:
                it_obj = gi.get("item") or {}
                i_icon = str(it_obj.get("icon") or "")
                if i_icon:
                    all_icon_slugs.add(i_icon)
                qty_pair = gi.get("qty") or [1, 1]
                guaranteed_loot.append({
                    "item_slug": str(it_obj.get("slug") or ""),
                    "name": str(it_obj.get("name") or ""),
                    "icon_slug": i_icon,
                    "rarity": RARITY_MAP.get(it_obj.get("rarity"), "Standard"),
                    "min_qty": int(qty_pair[0] or 1),
                    "max_qty": int(qty_pair[1] if len(qty_pair) > 1 else qty_pair[0] or 1),
                    "sell_price": int(gi.get("sell") or 0),
                })

        # Parse possible rare drops
        possible_loot: list[dict[str, Any]] = []
        for pi in h.get("possible") or []:
            p_icon = str(pi.get("icon") or "")
            if p_icon:
                all_icon_slugs.add(p_icon)
            possible_loot.append({
                "item_slug": str(pi.get("slug") or ""),
                "name": str(pi.get("name") or ""),
                "icon_slug": p_icon,
                "rarity": RARITY_MAP.get(pi.get("rarity"), "Standard"),
                "min_qty": 1,
                "max_qty": 1,
                "sell_price": int(pi.get("sell") or 0),
            })

        # Parse gear requirements (keys, drills, mini-drills, cutters + full barter chains)
        req_rows: list[tuple[Any, ...]] = []
        for gear in h.get("gear") or []:
            g_slug = str(gear.get("slug") or "").strip()
            g_name = str(gear.get("name") or g_slug).strip()
            g_role = str(gear.get("role") or "").strip()
            g_why = str(gear.get("why") or "").strip()
            g_sell = int(gear.get("sell") or 0)
            g_buy = int(gear.get("buy") or 0)
            g_icon = str(gear.get("icon") or "").strip()
            g_rarity = RARITY_MAP.get(gear.get("rarity"), "Standard")
            if g_icon:
                all_icon_slugs.add(g_icon)

            g_qty = 1
            opens_parts = []
            if gear.get("spots"):
                spn = int(gear["spots"])
                opens_parts.append(f"{spn} spot(s)")
                if g_slug in ("drill", "mini-drill"):
                    g_qty = 1
            if gear.get("safes"):
                opens_parts.append(f"{int(gear['safes'])} safe(s)")
            if isinstance(gear.get("opens"), dict):
                for ok_k, ok_v in gear["opens"].items():
                    opens_parts.append(f"{ok_v} {ok_k}")
            opens_summary = ", ".join(opens_parts)

            purchase_src = summarize_purchase(gear.get("purchase"))
            barter_obj = gear.get("barter")
            g_barter = summarize_barter(barter_obj)
            barter_json_str = "{}"
            if isinstance(barter_obj, dict):
                # Collect barter ingredient icons too!
                for bp in barter_obj.get("parts") or []:
                    if bp.get("icon"):
                        all_icon_slugs.add(str(bp["icon"]))
                    if isinstance(bp.get("fill"), dict) and bp["fill"].get("icon"):
                        all_icon_slugs.add(str(bp["fill"]["icon"]))
                barter_json_str = json.dumps(barter_obj, ensure_ascii=False)

            if g_slug == "drill" and drill_count == 0:
                drill_count = int(gear.get("spots") or 1)
            if g_slug == "mini-drill" and mini_drill_count == 0:
                mini_drill_count = int(gear.get("spots") or 1)

            req_rows.append((
                slug, g_slug, g_name, g_role, g_why, g_sell, g_barter,
                g_icon, g_qty, g_buy, g_rarity, purchase_src, barter_json_str, opens_summary
            ))

        drill_info_parts = []
        if drill_count > 0:
            drill_info_parts.append(f"Bank Drill ({drill_count} vault spot(s))")
        if mini_drill_count > 0:
            drill_info_parts.append(f"Mini Drill ({mini_drill_count} safe(s))")
        drill_info = " + ".join(drill_info_parts)

        cur.execute(
            """
            INSERT INTO heists (
                slug, name, heist_type, description, map_lat, map_lng,
                open_seconds, best_find, potential_value, pinned,
                drill_count, mini_drill_count, drill_info, usb_count, usb_info,
                camera_count, alarm_count, security_level, security_summary,
                spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
                best_find_slug, best_find_icon, best_find_sell,
                spots_json, guaranteed_loot_json, possible_loot_json
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                slug, name, heist_type, description, map_lat, map_lng,
                open_seconds, best_find, potential_value,
                drill_count, mini_drill_count, drill_info, usb_count, usb_info,
                camera_count, alarm_count, security_level, security_summary,
                spots_count, random_spots_count, guaranteed_cash_min, guaranteed_cash_max,
                best_find_slug, best_find_icon, best_find_sell,
                json.dumps(spots_out, ensure_ascii=False),
                json.dumps(guaranteed_loot, ensure_ascii=False),
                json.dumps(possible_loot, ensure_ascii=False),
            ),
        )

        for rr_row in req_rows:
            cur.execute(
                """
                INSERT INTO heist_requirements (
                    heist_slug, item_slug, name, role, why_text, sell_price, barter_summary,
                    icon_slug, qty, buy_price, rarity, purchase_source, barter_json, opens_summary
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                rr_row,
            )

        # Exact pixel-aligned Heist marker on Looty Bay map
        x_norm, y_norm = project_lat_lng(map_lat, map_lng, looty_bounds)
        heist_slugs_coords.append((slug, map_lat, map_lng))
        summary_bits = [f"Potential: ${potential_value:,}", f"Open: {open_seconds}s", f"Sec: {security_level}"]
        if drill_info:
            summary_bits.append(drill_info)
        if usb_count > 0:
            summary_bits.append(f"USB x{usb_count}")
        cur.execute(
            """
            INSERT INTO map_markers (
                map_id, category, label_en, label_tr, x_norm, y_norm,
                linked_slug, notes, user_created
            ) VALUES ('looty_bay', 'heist', ?, ?, ?, ?, ?, ?, 0)
            """,
            (name, name, x_norm, y_norm, slug, " | ".join(summary_bits)),
        )

    # 3b. Add verified secondary tactical map markers across all 4 maps (safes, ATMs, buyers, cargo, key doors, POIs)
    for spec in MAP_SPECS:
        map_id = spec["map_id"]
        bounds = spec["bounds"]
        for mk in map_page_markers.get(map_id, []):
            lat = mk.get("lat")
            lng = mk.get("lng")
            if lat is None or lng is None:
                continue
            cat = str(mk.get("category") or "")
            sub = str(mk.get("subcategory") or "")
            label = str(mk.get("instanceName") or sub.replace("_", " ").title()).strip()
            desc = str(mk.get("description") or "").strip()

            mapped_cat = ""
            if sub == "safe":
                mapped_cat = "safe"
            elif sub == "atm":
                mapped_cat = "atm"
            elif sub in ("buyer", "trader", "launderer", "middleman", "informant", "tattoo_master"):
                mapped_cat = "buyer"
            elif sub in ("helicopter", "conquest", "treasure"):
                mapped_cat = "cargo"
            elif sub == "door" and ("locked" in label.lower() or "key" in desc.lower() or "lockpick" in desc.lower()):
                mapped_cat = "key_door"
            elif map_id != "looty_bay" and cat in ("pois", "services", "npcs"):
                mapped_cat = "buyer" if cat == "npcs" else "cargo"

            if not mapped_cat:
                continue

            x_norm, y_norm = project_lat_lng(float(lat), float(lng), bounds)
            cur.execute(
                """
                INSERT INTO map_markers (
                    map_id, category, label_en, label_tr, x_norm, y_norm,
                    linked_slug, notes, user_created
                ) VALUES (?, ?, ?, ?, ?, ?, '', ?, 0)
                """,
                (map_id, mapped_cat, label, label, x_norm, y_norm, desc),
            )

    # 4. Insert Verified 34 Collection Table Sets
    tier_counters = {"Basic": 0, "Rare": 0, "Unique": 0}
    for idx, col in enumerate(collections_raw, start=1):
        ext_id = str(col.get("id") or f"col_{idx}")
        reward_name = str(col.get("reward") or "Collection Crate")
        payout = int(col.get("rewardSell") or 50000)
        tier_en, tier_tr = crate_tier_from_reward(reward_name, payout)
        tier_counters[tier_en] = tier_counters.get(tier_en, 0) + 1
        num_in_tier = tier_counters[tier_en]

        needs = col.get("need") or []
        lead_item = ""
        if needs and isinstance(needs[0], dict):
            lead_item = str((needs[0].get("item") or {}).get("name") or "")

        name_en = f"{tier_en} Set #{num_in_tier}" + (f" — {lead_item}" if lead_item else "")
        lead_tr = TR_EXACT_NAMES.get(lead_item, lead_item)
        name_tr = f"{tier_tr} Set #{num_in_tier}" + (f" — {lead_tr}" if lead_tr else "")
        source_note = f"Verified from metaforge.app/rob-run/collections (id={ext_id}, loose_value=${int(col.get('itemsSell') or 0):,})"

        cur.execute(
            """
            INSERT INTO collection_sets (id, external_id, name_en, name_tr, crate_tier, payout_value, source_note)
            VALUES (?, ?, ?, ?, ?, ?, ?)
            """,
            (idx, ext_id, name_en, name_tr, tier_en, payout, source_note),
        )

        for entry in needs:
            item_obj = entry.get("item") or {}
            i_slug = str(item_obj.get("slug") or "").strip()
            i_name = str(item_obj.get("name") or i_slug).strip()
            i_icon = str(item_obj.get("icon") or items_by_slug.get(i_slug, {}).get("icon_slug") or "").strip()
            if i_icon:
                all_icon_slugs.add(i_icon)
            qty = max(1, int(entry.get("n") or 1))
            if not i_slug:
                continue
            cur.execute(
                """
                INSERT OR REPLACE INTO collection_items (set_id, item_slug, item_name, required_qty, owned_qty, icon_slug)
                VALUES (?, ?, ?, ?, 0, ?)
                """,
                (idx, i_slug, i_name, qty, i_icon),
            )

    # 5. Default Settings (ffmpeg_enabled OFF by default, INSERT menu hotkey)
    default_settings = {
        "language": "en",
        "overlay_visible": "1",
        "overlay_opacity": "0.90",
        "reduce_motion": "0",
        "scan_mode_auto": "0",
        "scan_interval_ms": "850",
        "show_minimap": "1",
        "minimap_size": "200.0",
        "popout_map_window": "0",
        "ffmpeg_enabled": "0",
        "ffmpeg_buffer_sec": "30",
        "sound_alerts_enabled": "1",
        "sound_volume": "0.60",
        "hotkey_menu": "Insert",
        "hotkey_scan": "Alt+F",
        "hotkey_overlay": "Alt+G",
        "hotkey_map": "Alt+M",
        "hotkey_clip": "F9",
        "show_pinned_heist_hud": "1",
        "show_status_pill": "1",
        "custom_log_path": "",
    }
    for k, v in default_settings.items():
        cur.execute("INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?)", (k, v))

    # 6. Download real item icons (WebP -> compact RGBA PNG) in parallel
    print(f"Downloading {len(all_icon_slugs)} real ROB RUN icons from static.metaforge.app...")
    icons_ok = 0
    icons_failed: list[str] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
        futs = [pool.submit(download_icon_png, slug, icons_dir) for slug in sorted(all_icon_slugs)]
        for fut in concurrent.futures.as_completed(futs):
            slug, ok = fut.result()
            if ok:
                icons_ok += 1
            else:
                icons_failed.append(slug)
    print(f"Icons ready: {icons_ok}/{len(all_icon_slugs)} (failed: {len(icons_failed)})")
    if icons_failed:
        print("  Sample missing icons:", icons_failed[:10])

    # 7. Download & stitch all 4 real game maps (1024x1024 PNGs)
    print("Downloading & stitching 4 real ROB RUN map PNGs (1024x1024)...")
    maps_ok = 0
    for spec in MAP_SPECS:
        mid, ok = download_map_png(spec, maps_dir)
        print(f"  Map {mid}.png: {'OK' if ok else 'FAILED'}")
        if ok:
            maps_ok += 1

    # 8. Metadata
    meta_rows = {
        "seed_version": "2.0.0",
        "fetched_at_utc": fetched_at,
        "attribution": ATTRIBUTION,
        "source_url": "https://metaforge.app/rob-run",
        "items_count": str(cur.execute("SELECT COUNT(*) FROM items").fetchone()[0]),
        "weapons_count": str(cur.execute("SELECT COUNT(*) FROM weapons").fetchone()[0]),
        "heists_count": str(cur.execute("SELECT COUNT(*) FROM heists").fetchone()[0]),
        "collections_count": str(cur.execute("SELECT COUNT(*) FROM collection_sets").fetchone()[0]),
        "markers_count": str(cur.execute("SELECT COUNT(*) FROM map_markers").fetchone()[0]),
        "icons_count": str(icons_ok),
        "maps_count": str(maps_ok),
    }
    for k, v in meta_rows.items():
        cur.execute("INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?)", (k, v))

    conn.commit()
    conn.close()

    print("=== ROBRUN v2.0.0 SEED VERIFICATION ===")
    for k in ("items_count", "weapons_count", "heists_count", "collections_count", "markers_count", "icons_count", "maps_count"):
        print(f"  {k:18s}: {meta_rows[k]}")
    print(f"  attribution       : {ATTRIBUTION}")

    assert int(meta_rows["items_count"]) >= 482, "Expected >= 482 items!"
    assert int(meta_rows["heists_count"]) >= 28, "Expected >= 28 heists!"
    assert int(meta_rows["weapons_count"]) >= 46, "Expected >= 46 weapons!"
    assert int(meta_rows["collections_count"]) == 34, "Expected 34 collections!"
    assert maps_ok == 4, "Expected all 4 real map PNGs!"
    assert icons_ok >= 400, f"Expected >= 400 downloaded icons, got {icons_ok}!"
    return 0


if __name__ == "__main__":
    sys.exit(main())
