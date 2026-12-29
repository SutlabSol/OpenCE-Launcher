"""SPV3.4 UI overhaul, 15-skull decimal encoding, 8-arena Firefight previews, and MRT VISR regression tests."""
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from harness import CHECK_FAILED, ROOT, build, function, mutated, read, run, structure  # noqa: E402


def _generated(fault_skulls=False, fault_visr=False):
    os_hs_c = read("port/linux/game/opensauce_hs.c")
    maps_c = read("port/linux/game/spv3_maps.c")
    coop_c = read("port/linux/game/spv3_coop.c")

    pack_fn = function(os_hs_c, "opensauce_spv3_skulls_pack")
    if fault_skulls:
        pack_fn = mutated(
            pack_fn,
            "return mask;",
            "return (mask & 0L) + (opensauce_speed_hack_log_level & 0x7FFFL);",
        )

    visr_fn = function(coop_c, "spv3_visr_classify_raw")
    if fault_visr:
        visr_fn = mutated(
            visr_fn,
            "if (is_dead)\n\t\t\treturn 6;",
            "if (0 && is_dead)\n\t\t\treturn 6;",
        )

    meta_match = re.search(
        r"static\s+const\s+struct\s+spv3_map_metadata\s+spv3_campaign_meta\[\]\s*=\s*\{.*?\};",
        maps_c,
        flags=re.DOTALL,
    )
    assert meta_match, "spv3_campaign_meta table not found in spv3_maps.c"

    parts = [
        "#ifndef NUMBEROF\n#define NUMBEROF(a) ((long)(sizeof(a) / sizeof((a)[0])))\n#endif",
        structure(maps_c, "spv3_map_metadata"),
        meta_match.group(0),
        function(os_hs_c, "opensauce_pow10"),
        pack_fn,
        function(os_hs_c, "opensauce_spv3_skulls_unpack"),
        function(os_hs_c, "opensauce_spv3_get_skulls_mask"),
        function(os_hs_c, "opensauce_spv3_set_skulls_mask"),
        function(maps_c, "spv3_level_stem"),
        function(maps_c, "spv3_contains_ci"),
        function(maps_c, "spv3_maps_campaign_group_for_level"),
        function(maps_c, "spv3_maps_firefight_arena_for_level"),
        function(maps_c, "spv3_maps_preview_frame"),
        visr_fn,
    ]
    return (("under_test.inc", "\n\n".join(parts)),)


@pytest.mark.parametrize(
    "case",
    ["skulls-decimal-roundtrip", "map-groups-and-arenas", "visr-classification"],
)
def test_spv3_ui_visr_c(case):
    status, output = run(build("spv3_ui_visr", _generated()), case)
    assert status == 0, output


def test_spv3_skulls_decimal_negative_control():
    status, output = run(build("spv3_ui_visr", _generated(fault_skulls=True)), "skulls-decimal-roundtrip")
    assert status == CHECK_FAILED, output


def test_spv3_visr_dead_biped_negative_control():
    status, output = run(build("spv3_ui_visr", _generated(fault_visr=True)), "visr-classification")
    assert status == CHECK_FAILED, output


def test_spv3_skulls_and_lobby_menus_exist():
    server_xml = ET.fromstring(read("port/assets/menus/spv3/server_settings.xml"))
    server_widgets = {w.get("name"): w for w in server_xml.findall("widget")}
    base = "main_menu/spv3/server_settings/"

    options_menu = server_widgets[base + "options_menu"]
    row_widgets = [c.get("widget") for c in options_menu.findall("child")]
    assert base + "op_spv3_skulls" in row_widgets
    assert base + "op_firefight_options" in row_widgets
    assert base + "spv3_skulls/spv3_skulls_screen" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_list" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_pic" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_bar" in server_widgets
    assert base + "spv3_skulls/spv3_skulls_count" in server_widgets
    skulls_screen_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_screen"].findall("child")]
    assert "main_menu/new_select/sel_list_desc_bkd" not in skulls_screen_children
    skulls_list_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_list"].findall("child")]
    assert all(f"{base}spv3_skulls/list_item_{i}" in skulls_list_children for i in range(16))
    skulls_desc_children = [c.get("widget") for c in server_widgets[base + "spv3_skulls/spv3_skulls_desc"].findall("child")]
    assert all(f"{base}spv3_skulls/spv3_skull_chk_{i}" in skulls_desc_children for i in range(16))

    lobby_xml = ET.fromstring(read("port/assets/menus/spv3/lobby.xml"))
    lobby_widgets = {w.get("name"): w for w in lobby_xml.findall("widget")}
    lbase = "main_menu/spv3/lobby/"
    bar_children = list(lobby_widgets[lbase + "lobby_button_bar"].findall("child"))
    bar_names = [c.get("widget") for c in bar_children]
    assert lbase + "lobby_button_change_map" in bar_names
    assert lbase + "lobby_button_server_settings" in bar_names
    assert lbase + "lobby_button_skulls" not in bar_names

    # Check non-overlapping lobby button spacing (>= 10px)
    coords = {c.get("widget"): (int(c.get("x")), int(lobby_widgets[c.get("widget")].get("width"))) for c in bar_children}
    for left_name, right_name in (
        (lbase + "lobby_button_change_map", lbase + "lobby_button_server_settings"),
        (lbase + "lobby_button_server_settings", lbase + "lobby_button_start"),
        (lbase + "lobby_button_team", lbase + "lobby_button_start"),
        (lbase + "lobby_button_start", lbase + "lobby_button_add"),
        (lbase + "lobby_button_add", lbase + "lobby_button_leave"),
    ):
        lx, lw = coords[left_name]
        rx, rw = coords[right_name]
        assert rx - (lx + lw) >= 10, f"Gap between {left_name} and {right_name} too small"
        assert rx + rw <= 636

    # Check >= 14px gap on dedicated SPV3 Setup / Skulls / Map / Difficulty bottom bars
    for rel, bar_name in (
        ("port/assets/menus/spv3/server_settings.xml", base + "button_bar"),
        ("port/assets/menus/spv3/server_settings.xml", base + "spv3_skulls/spv3_skulls_button_bar"),
        ("port/assets/menus/spv3/mp_map_select.xml", "main_menu/spv3/mp_map_select/mp_map_select_button_bar"),
        ("port/assets/menus/spv3/difficulty_select.xml", "main_menu/spv3/difficulty_select/difficulty_select_button_bar"),
    ):
        tree = ET.parse(ROOT / rel)
        wmap = {w.get("name"): w for w in tree.findall("widget")}
        kids = [c for c in wmap[bar_name].findall("child") if c.get("x") is not None]
        if len(kids) >= 2:
            assert int(kids[-1].get("x")) - (int(kids[-2].get("x")) + 128) >= 14, bar_name

    # Stock OpenCE 1.1.0 menus must remain free of SPV3-only controls and screens
    ce_server = read("port/assets/menus/ce/main_menu.multiplayer_type_select.server_settings.xml")
    ce_lobby = read("port/assets/menus/ce/main_menu.multiplayer_type_select.lobby.xml")
    assert "op_spv3_skulls" not in ce_server
    assert "op_firefight_options" not in ce_server
    assert "lobby_button_change_map" not in ce_lobby
    assert "lobby_button_server_settings" not in ce_lobby

    menu_funcs = read("port/linux/game/menu_functions.c")
    assert "SERVER_SETTINGS_VISIBLE_ROWS = 10" in menu_funcs
    assert "SPV3_SKULL_UI_ROWS = 16" in menu_funcs
    assert "server_settings_from_lobby" in menu_funcs
    assert "lobby_open_server_settings" in menu_funcs
    assert '"port lobby server settings"' in menu_funcs
    assert '"port spv3 lobby update"' in menu_funcs
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "pc_menu_map_selection_active")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "pc_menu_lobby_scroll")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "gametype_selection_list")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(menu_funcs, "gametype_editor_page")
    rows_fn = function(menu_funcs, "map_kind_rows_update")
    assert "pc_menu_map_selection_active" in rows_fn
    assert "list_item_arrows" in rows_fn
    assert "scroll_up_button" in rows_fn
    desc_fn = function(menu_funcs, "map_description_show")
    assert "replay_level_right_name" in desc_fn
    assert "replay_level_right_data" in desc_fn
    assert "mcc_folder_name" in desc_fn
    map_sel_c = read("port/linux/game/menu_map_selection.c")
    assert "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()" in function(map_sel_c, "menu_map_selection_rows")
    menu_tags = read("port/linux/game/menu_tags.c")
    assert '"port lobby server settings"' in menu_tags
    assert '"port spv3 lobby update"' in menu_tags
    ui_widget_c = read("source/interface/ui_widget.c")
    assert '!strcmp(widget->name, "spv3_skulls_list")' in ui_widget_c
    assert "ui_widget_spv3_draw_unicode_shadow" in ui_widget_c
    assert "pc_menu_widget_is_spv3_pill_button" in ui_widget_c
    lp_art_c = read("port/linux/src/launchpad_art.c")
    assert "3_2_pp_based_background" in lp_art_c
    assert "lp_draw_spv3_focus_bar" in lp_art_c
    assert "lp_draw_spv3_quit_dialog" in lp_art_c
    assert "lp_clean_quitdialog" not in lp_art_c

    bitmaps_xml = read("port/assets/menus/ce/bitmaps.xml")
    assert "main_menu/multiplayer_type_select/server_settings/spv3_skulls/header_spv3_skulls" in bitmaps_xml
    rel_png = "ce/port/main_menu/multiplayer_type_select/server_settings/spv3_skulls/header_spv3_skulls.png"
    menus_json = json.loads(read("port/assets/menus/menus.json"))
    assert rel_png in menus_json["files"]
    for spv3_rel in (
        "spv3/difficulty_select.xml",
        "spv3/lobby.xml",
        "spv3/mp_map_select.xml",
        "spv3/quit_select.xml",
        "spv3/server_settings.xml",
    ):
        assert spv3_rel in menus_json["files"]
    assert (ROOT / "port/assets/menus" / rel_png).is_file()


def test_spv3_lumoria_thermal_ssr_rain_skulls_coop_and_version():
    os_hs_c = read("port/linux/game/opensauce_hs.c")
    os_hs_h = read("port/linux/game/opensauce_hs.h")
    coop_c = read("port/linux/game/spv3_coop.c")
    menu_tags_c = read("port/linux/game/menu_tags.c")
    render_c = read("source/render/render.c")
    hs_ext_c = read("source/hs/hs_library_external.c")
    water_c = read("source/rasterizer/xbox/rasterizer_xbox_water.c")
    d3d8_gl_c = read("port/linux/src/d3d8_gl.c")
    nv2a_psh_c = read("port/linux/src/nv2a_psh.c")
    post_c = read("port/linux/src/xgpu_post.c")

    # 1. Lumoria 13-layer visor overlay
    assert "opensauce_lumoria_visor_bitmap_names[OPENSAUCE_VISOR_LAYER_COUNT]" in os_hs_c
    assert 'opensauce_stristr(name, "lumoria_hud")' in os_hs_c
    assert "lumoria_visor_layout[XGPU_SPV3_VISOR_LAYERS]" in post_c

    # 2. Campaign Co-op terminal scripted UI routing
    assert "spv3_coop_host_handle_scripted_ui_widget" in os_hs_c
    assert "last_terminal_slot" in coop_c
    assert "state.firefight_max_lives == my_slot" in coop_c

    # 3. Thermal ironbow LUT + 0..7 MRT
    assert "spv3_thermal_ironbow" in post_c
    assert "GL_RG8" in d3d8_gl_c
    assert "uniform vec2 spv3_visr_class" in nv2a_psh_c
    assert "thermal > 0.01f" in function(os_hs_c, "opensauce_hs_visr_active")

    # 4. Solid armor ability icons (CE/SPV3 direct shield_vitality + client fallback)
    assert "cache_subengine_is_custom_edition_family()" in function(hs_ext_c, "hs_object_set_shield")
    assert "armor_module" in function(coop_c, "spv3_coop_client_tick")

    # 5. Skulls checkmarks (additive blend + menu no-unpack protection)
    assert "opensauce_hs_draw_skulls_ui" in os_hs_h
    assert "opensauce_hs_draw_skulls_ui();" in render_c
    draw_skulls = function(os_hs_c, "opensauce_hs_draw_skulls_ui")
    assert "framebuffer_blend_function = 3;" in draw_skulls
    assert "opensauce_skulls_ui_session_touched" in os_hs_c

    # 6. Per-surface SSR reflectivity masking + exact full-res texelFetch SSR normals (no horizontal slices)
    assert water_c.count("halo_spv3_ssr_set_reflectivity(0.95f, TRUE)") == 1
    assert "visr_id_texture" in post_c
    assert "textureSize(depth_texture, 0)" in post_c
    assert "texelFetch(depth_texture" in post_c
    assert "uv_from_tc(" in post_c
    assert "texelFetch(visr_id_texture" in post_c
    assert "for (int b = 0; b < 3; b++)" in post_c

    # 7. Discrete rain visor droplets
    assert "opensauce_rain_frequency" in os_hs_c
    assert "drop_uv_off" in post_c

    # 8. SPV3 Co-op multiplayer menu removes CO-OP OPTIONS + blueline cleanly
    assert 'strcmp(child_leaf, "multiplayer_type_gametypes_item")' in menu_tags_c
    assert 'strcmp(name, "main_menu/blueline")' in menu_tags_c
    assert "if (launchpad_is_spv3_theme_active())" in menu_tags_c

    # 9. OpenCE 1.1.0a controller navigation & PC virtual keyboard stay isolated from SPV3.4 and Xbox modes
    glyphs_c = read("port/linux/game/menu_button_glyphs.c")
    menu_funcs_c = read("port/linux/game/menu_functions.c")
    vk_c = read("source/interface/virtual_keyboard.c")
    guard = "launchpad_is_spv3_theme_active() || menu_tags_xbox_quit_only()"
    assert guard in function(glyphs_c, "menu_controller_navigation")
    assert guard in function(glyphs_c, "menu_postgame_prompts")
    assert guard in function(menu_funcs_c, "pc_menu_controller_button")
    assert guard in function(menu_funcs_c, "pc_menu_controller_prompt")
    assert "quit_button_launchpad" in function(menu_funcs_c, "pc_menu_controller_button")
    assert "port_name_entry_active" in vk_c
    assert "!launchpad_is_spv3_theme_active() && !menu_tags_xbox_quit_only() && name_entry_active()" in function(vk_c, "port_name_entry_active")

    # v3.5.6 bug-sweep regression guards
    assert "for (i = 4; i <= 9; i++)" in post_c
    assert "spv3_visr_mrt_end_frame" in d3d8_gl_c
    assert "spv3_visr_mrt.scene_fb = 0;" in function(d3d8_gl_c, "framebuffers_forget")
    assert '{ "off", "low", "mid", "high" }' in os_hs_c
    vm_c = read("port/linux/game/spv3_viewmodels.c")
    assert "cache_subengine_is_spv3()" in function(vm_c, "spv3_vm_is_spv3_context")

    # Launchpad update UI badges + restyled banner (v3.6.1)
    lp_art_c = read("port/linux/src/launchpad_art.c")
    lp_xml = read("port/assets/menus/ce/main_menu.launchpad.xml")
    assert 'png="launchpad:badge_update_0" width="121" height="23"' in lp_xml
    assert 'png="launchpad:badge_update_1" width="121" height="23"' in lp_xml
    assert 'widget="main_menu/launchpad/badge_opence" x="95" y="263"' in lp_xml
    assert 'widget="main_menu/launchpad/badge_spv3" x="95" y="381"' in lp_xml
    assert 'png="launchpad:update_banner" width="474" height="21"' in lp_xml
    assert 'widget="main_menu/launchpad/update_banner" x="83" y="451"' in lp_xml
    assert 'ui\\small_ui' not in lp_xml.split('name="main_menu/launchpad/update_banner"')[1].split("</widget>")[0]
    assert "badge_update_0" in lp_art_c and "badge_update_1" in lp_art_c
    assert "launchpad_art_set_banner_text" in lp_art_c
    assert "halo_menus_art_invalidate_launchpad_spec" in read("port/linux/src/menu_files.c")
    assert "int updater_is_available(void)" in read("port/linux/src/updater.c")
    assert "updater_is_available()" in function(menu_funcs_c, "launchpad_ui_update")
    assert "updater_is_available()" in read("port/linux/src/launchpad_pre.c")

    # SemVer 3.6.4 synchronized across all manifests
    assert "3.6.4" in read("README.md")
    assert "v3.6.4" in read("port/windows/halo.rc")
    assert "3,6,4," in read("tools/windows_build.py")
    assert '"3.6.4"' in read("port/android/app/build.gradle")
    menu_tags_c = read("port/linux/game/menu_tags.c")
    assert "multiplayer_type_create_split_item" in menu_tags_c
    ui_data_c = read("source/interface/ui_widget_game_data_input_functions.c")
    assert "launchpad_is_spv3_theme_active()" in function(ui_data_c, "set_textbox_to_build_number")
