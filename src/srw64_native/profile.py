"""Compile an immutable play profile; display choices never select another ROM."""
from __future__ import annotations

import json
from pathlib import Path

from . import rule_settings
from .assets import compile_art, inside, portrait_lookup, unit_lookup
from .catalog import compile_locale, sha, source_catalog

UI_KEYS = {"settings_error", "manual", "auto", "fast", "skip", "font_size", "controls", "history_title", "history_controls",
           "name_title", "name_cancel", "name_review", "name_step_player", "name_step_partner", "name_step_review", "name_review_hint", "name_start",
           "name_step_select", "select_title", "select_hint", "select_super", "select_real", "select_male",
           "select_female", "select_confirm", "select_keyboard_hint", "review_keyboard_hint", "name_unit", "name_pilot"}
# The randomizer's page of the new game (name_page.cpp).
UI_KEYS |= {"random_step", "random_title", "random_next", "random_back", "random_heading", "random_lede", "random_off", "random_full", "random_keep",
            "random_stats", "random_stats_note", "random_spirits", "random_spirits_note", "random_skills", "random_skills_note", "random_seed", "random_seed_note", "random_roll", "random_current", "random_keyboard_hint"}
# The 选项 menu and settings window label one item per optional rule, so those keys follow the catalog.
UI_KEYS |= {"options_menu", "rules_menu", "rules_original", "rules_all", "rules_note", "rules_defaults",
            "rules_group_corrections", "rules_group_difficulty", "settings_open", "settings_title",
            "settings_language", "settings_language_note", "settings_region", "settings_region_note", "region_tw", "region_hk",
            "settings_images", "settings_images_original", "settings_images_hd", "settings_images_note",
            "settings_map_unit_icons", "settings_map_unit_icons_original", "settings_map_unit_icons_hd", "settings_map_unit_icons_note",
            "settings_msaa", "settings_msaa_on", "settings_msaa_off", "settings_msaa_note", "settings_msaa_restart",
            "settings_aspect", "settings_aspect_wide", "settings_aspect_original", "settings_aspect_note",
            "settings_window", "settings_window_windowed", "settings_window_fullscreen", "settings_window_note",
            "settings_window_size", "settings_window_size_note",
            "settings_launch_fullscreen", "settings_launch_fullscreen_off", "settings_launch_fullscreen_on",
            "settings_ui_size", "settings_ui_size_standard", "settings_ui_size_large", "settings_ui_size_largest", "settings_ui_size_note",
            "settings_battle_ui", "settings_battle_ui_native", "settings_battle_ui_hd", "settings_battle_ui_original", "settings_battle_ui_note",
            "settings_intermission_ui", "settings_intermission_ui_native", "settings_intermission_ui_original", "settings_intermission_ui_note",
            "settings_name_entry_ui", "settings_name_entry_ui_native", "settings_name_entry_ui_original", "settings_name_entry_ui_note",
            "refund_notice", "map_miss", "screenshot_saved", "screenshot_failed", "dialogue_text_status", "dialogue_reload", "font_credit"}
# The phone's touch controls, one label per function (docs/design/touch-controls.md §5).
UI_KEYS |= {"touch_settings", "touch_ok", "touch_back", "touch_close", "touch_start", "touch_l1", "touch_r1", "touch_l2", "touch_r2", "touch_next_page", "touch_prev_page", "touch_skip", "touch_stop_skip", "touch_next_line", "touch_fast", "touch_hold_fast", "touch_auto", "touch_select", "touch_info", "touch_prev_unit", "touch_next_unit", "touch_prev_enemy", "touch_next_enemy", "touch_move_here", "touch_cancel", "touch_farthest", "touch_prev_target", "touch_next_target", "touch_skip_battle", "touch_continue", "touch_history", "touch_animation"}
# Custom campaign notices (src/host/link_page.cpp, src/host/mini_stage.hpp).
UI_KEYS |= {"campaign_link_blocked", "campaign_scene_unmapped"}
# The MOD manager and its extra scenarios (DLC) page (src/native/ui/frontend.cpp).
UI_KEYS |= {"dlc_leave", "dlc_start", "dlc_note", "dlc_empty", "dlc_enter", "dlc_stages", "dlc_saves", "dlc_new", "dlc_entered", "dlc_left",
            "mod_open", "mod_title", "mod_page_campaigns", "mod_page_art", "mod_page_dialogue", "mod_page_audio", "mod_hint",
            "mod_playing", "mod_current", "mod_title_only", "mod_art_installed", "mod_art_missing", "mod_art_note",
            "mod_dialogue_reload", "mod_dialogue_reload_note", "mod_dialogue_locale", "mod_dialogue_note", "mod_audio_note",
            "mod_row", "mod_row_note"}
# The title's Library (src/native/ui/frontend.cpp, src/host/library.cpp).
UI_KEYS |= {"library_open", "library_title", "library_tab_units", "library_tab_pilots", "library_hint", "library_hint_pad",
            "library_growth_note", "library_no_stats", "library_no_weapons", "library_work_other", "library_work_mod", "library_double_move", "library_spirit_note",
            "library_cap", "library_cap_value", "library_slots", "library_full", "library_type", "library_critical", "library_morale", "library_unlock", "library_combo", "library_full_note", "library_type_line", "library_ally", "library_enemy", "library_sub_pilot", "library_fairy", "library_love", "library_love_mutual", "library_love_one_way", "library_spirit_cost", "library_skill_note", "library_row", "library_row_note", "viewer_row", "viewer_row_note"}
# The Library's map movies (動画 / 动画 tab, src/host/map_movie.hpp).
UI_KEYS |= {"library_tab_movies", "library_movie_kind_combine", "library_movie_kind_aura_road", "library_movie_kind_change",
            "library_movie_unused", "library_movie_scenes", "library_movie_seconds", "library_movie_when", "library_movie_units",
            "library_movie_when_combattler", "library_movie_when_aura_road", "library_movie_when_unused", "library_movie_when_change",
            "library_movie_when_godmars", "library_movie_play", "library_movie_pause", "library_movie_replay", "library_movie_back",
            "library_movie_forward", "library_movie_loop", "library_movie_original", "library_movie_hd", "library_movie_note", "library_movie_failed", "library_movie_hint",
            "library_movie_hint_pad"} | {f"library_movie_title_{n}" for n in range(12)}
# The stage info page (src/native/ui/frontend.cpp, docs/design/stage-info.md).
UI_KEYS |= {"quit_open", "quit_title", "quit_text", "quit_yes", "title_return_open", "title_return_title", "title_return_text", "title_return_note", "title_return_yes", "title_return_no", "title_return_unavailable", "title_return_failed", "menu_title_return"}
UI_KEYS |= {"resume_title", "resume_text_map", "resume_text_intermission", "resume_note", "resume_yes", "resume_no"}
UI_KEYS |= {"touch_quick_load", "touch_screenshot", "quick_load_open", "quick_load_title", "quick_load_text", "quick_load_note", "quick_load_yes", "quick_load_no", "quick_load_none", "quick_load_other_stage", "quick_load_unavailable", "quick_load_done", "quick_load_failed"}
UI_KEYS |= {"touch_stage_info", "stage_info_ark", "stage_info_brad", "stage_info_done", "stage_info_enemies", "stage_info_episode", "stage_info_hint", "stage_info_hint_pad", "stage_info_kills", "stage_info_manami", "stage_info_missed", "stage_info_missing", "stage_info_na", "stage_info_next", "stage_info_no_enemies", "stage_info_no_secrets", "stage_info_not_started", "stage_info_open", "stage_info_others", "stage_info_pending", "stage_info_retreat", "stage_info_row", "stage_info_row_note", "stage_info_secrets", "stage_info_serein", "stage_info_step", "stage_info_third", "stage_info_title", "stage_info_unavailable"}
# MOD packages (frontend.cpp mod_installed_page, mod_library.hpp).
UI_KEYS |= {"mod_error_already", "mod_error_archive", "mod_error_conflict", "mod_error_cycle", "mod_error_dependency_off", "mod_error_dependency_version", "mod_error_duplicate", "mod_error_folder", "mod_error_game", "mod_error_manifest", "mod_error_missing", "mod_error_needs_hd", "mod_error_no_folder", "mod_error_no_manifest", "mod_error_not_package", "mod_error_other", "mod_error_write", "mod_folder_open", "mod_folder_row", "mod_folder_row_note", "mod_has_art", "mod_has_campaign", "mod_has_challenge", "mod_has_data", "mod_has_dialogue", "mod_has_music", "mod_has_languages", "mod_has_names", "mod_has_nothing", "mod_has_rules", "mod_has_story", "mod_has_voices", "mod_install_busy", "mod_install_failed", "mod_install_note", "mod_installed", "mod_language_restart", "mod_installing", "mod_none", "mod_not_applied", "mod_page_installed", "mod_remove", "mod_remove_confirm", "mod_remove_failed", "mod_removed", "mod_save_needs", "mod_save_needs_unknown", "mod_status_off", "mod_status_on", "mod_status_problem", "mod_turn_off", "mod_turn_on", "mod_updated"}
# The pilot ability page's kill count (frontend.cpp ability pages).
UI_KEYS |= {"ability_kills"}
# Carrying finished hidden elements into a later playthrough (legacy.cpp, frontend.cpp stage_panel).
UI_KEYS |= {"stage_info_done_inherited", "stage_info_ever", "stage_info_legacy", "legacy_joined"}
# The battle viewer on the title (docs/design/battle-viewer.md).
UI_KEYS |= {"viewer_attacker", "viewer_back", "viewer_badge_default", "viewer_badge_now", "viewer_cat_air", "viewer_cat_all", "viewer_cat_ground", "viewer_cat_space", "viewer_choose_counter_weapon", "viewer_choose_pilot_crew", "viewer_choose_result_att", "viewer_choose_result_def", "viewer_choose_scene", "viewer_choose_song", "viewer_choose_unit", "viewer_choose_weapon", "viewer_confirm", "viewer_counter_off", "viewer_counter_on", "viewer_counter_weapon", "viewer_default", "viewer_defender", "viewer_destroy", "viewer_dmg_big", "viewer_dmg_left", "viewer_dmg_mid", "viewer_dmg_small", "viewer_dmg_title", "viewer_gate_no_barrier", "viewer_gate_no_bunshin", "viewer_gate_no_shield", "viewer_gate_no_skill", "viewer_gate_no_sword", "viewer_gate_not_beam", "viewer_gate_short_barrier", "viewer_gate_short_parry", "viewer_gate_short_shield", "viewer_gate_unparryable", "viewer_help_pilot", "viewer_help_song", "viewer_help_unit_default", "viewer_help_weapon", "viewer_help_weapon_parry", "viewer_hint", "viewer_hint_pad", "viewer_keep_pilot", "viewer_listen", "viewer_listen_note", "viewer_listen_stop", "viewer_note_barrier", "viewer_note_bunshin", "viewer_note_dodge", "viewer_note_hit", "viewer_note_parry", "viewer_note_shield", "viewer_open", "viewer_pilot", "viewer_pop_hint", "viewer_pop_hint_pad", "viewer_pop_hint_page", "viewer_pop_hint_page_pad", "viewer_previewing", "viewer_res_barrier", "viewer_res_bunshin", "viewer_res_dodge", "viewer_res_hit", "viewer_res_parry", "viewer_res_shield", "viewer_res_title", "viewer_rest", "viewer_row", "viewer_row_counter_hit", "viewer_row_hit", "viewer_row_note", "viewer_row_scene", "viewer_scene_base", "viewer_scene_bridge", "viewer_scene_cave", "viewer_scene_city", "viewer_scene_desert", "viewer_scene_earth", "viewer_scene_forest", "viewer_scene_fortress", "viewer_scene_harbor", "viewer_scene_moon", "viewer_scene_mountains", "viewer_scene_note", "viewer_scene_other", "viewer_scene_otherworld", "viewer_scene_plains", "viewer_scene_rocks", "viewer_scene_ruins", "viewer_scene_sea", "viewer_scene_sky", "viewer_scene_snow", "viewer_scene_space", "viewer_scene_village", "viewer_scene_wasteland", "viewer_song_attacker", "viewer_song_hint", "viewer_song_hint_pad", "viewer_song_keep", "viewer_start", "viewer_sum_damage", "viewer_sum_rest", "viewer_sum_unhurt", "viewer_swap", "viewer_title", "viewer_unit", "viewer_weapon"}
# The About page's links and the update check (frontend.cpp, src/host/update_check.hpp).
UI_KEYS |= {"about_link_issues", "about_link_site", "about_link_source", "menu_about", "menu_check_updates", "settings_about_links", "settings_about_links_note", "settings_about_tagline", "settings_update", "settings_update_auto", "settings_update_auto_note", "settings_update_auto_off", "settings_update_auto_on", "update_ask_note", "update_ask_off", "update_ask_on", "update_ask_text", "update_check", "update_download", "update_notes", "update_open_failed", "update_status_available", "update_status_checking", "update_status_current", "update_status_failed", "update_status_unchecked", "update_title_hint",
            "settings_update_hd", "update_hd_installed", "update_hd_unknown", "update_hd_missing", "update_hd_available", "update_hd_manual", "update_hd_incomplete", "update_notice_hd_incomplete",
            "update_hd_download", "update_title_hint_hd", "update_notice", "update_notice_hd", "settings_update_text", "update_text_none", "update_text_installed", "update_text_bypassed", "update_text_downloading", "update_text_failed", "update_text_use_update", "update_text_use_bundled", "update_text_notice",
            "update_hd_import", "update_hd_import_confirm", "update_hd_import_note", "update_hd_import_warning"}
# The View menu and the Windows menu bar (src/native/ui/app_menu.hpp).
UI_KEYS |= {"menu_view", "menu_fullscreen", "menu_window_scale", "menu_game", "menu_exit", "menu_tools", "menu_screenshot", "menu_images_hd", "menu_speed", "menu_quick_load", "menu_export_logs", "menu_help", "menu_info_copied"}
# The frame-rate readout (settings show_fps).
UI_KEYS |= {"settings_fps", "settings_fps_off", "settings_fps_on", "settings_fps_note"}
UI_KEYS |= {"settings_refresh", "settings_refresh_display", "settings_refresh_original", "settings_refresh_60", "settings_refresh_note"}
# 2x speed (frontend.cpp toggle_speed, game_speed.hpp).
UI_KEYS |= {"settings_speed", "settings_speed_1x", "settings_speed_2x", "settings_speed_3x", "settings_speed_4x", "settings_speed_note", "speed_notice_1x", "speed_notice_2x", "speed_notice_3x", "speed_notice_4x", "touch_speed", "pause_notice_on", "pause_notice_off", "menu_pause"}
# The dialogue controls bar: auto-hidden or always shown (settings dialogue_hints).
UI_KEYS |= {"settings_mod_music", "settings_mod_music_on", "settings_mod_music_off", "settings_mod_music_volume", "settings_mod_music_note"}
UI_KEYS |= {"settings_mod_voice", "settings_mod_voice_on", "settings_mod_voice_off", "settings_mod_voice_volume", "settings_mod_voice_note",
            "settings_mod_voice_speed", "settings_mod_voice_speed_follow", "settings_mod_voice_speed_original", "settings_mod_voice_speed_mute", "settings_mod_voice_speed_note",
            "settings_mod_voice_wait", "settings_mod_voice_wait_on", "settings_mod_voice_wait_off", "settings_mod_voice_wait_note"}
UI_KEYS |= {"settings_dialogue_hints", "settings_dialogue_hints_auto", "settings_dialogue_hints_always", "settings_dialogue_hints_note"}
UI_KEYS |= {"settings_mouse", "settings_mouse_on", "settings_mouse_off", "settings_mouse_note"}
UI_KEYS |= {"settings_dialogue_font_size", "settings_dialogue_font_size_note"}
# The web maker link switch on the About page and its question (settings web_link, web_link.hpp).
UI_KEYS |= {"settings_web_link", "settings_web_link_on", "settings_web_link_off", "settings_web_link_note", "settings_web_link_status", "settings_web_link_failed", "web_link_ask_title", "web_link_ask_text", "web_link_ask_note", "web_link_ask_yes", "web_link_ask_no", "web_link_not_title", "web_link_busy"}
# The debug interface switch on the About page (settings debug_interface).
UI_KEYS |= {"settings_debug", "settings_debug_on", "settings_debug_off", "settings_debug_note", "settings_debug_note_android", "settings_debug_forced",
            "settings_debug_status", "settings_debug_run", "settings_debug_copy", "debug_interface_notice"}
# The Feedback page (frontend.cpp feedback_page, bug_report.hpp).
UI_KEYS |= {"settings_report", "settings_report_note", "settings_report_export", "settings_report_issue",
            "settings_report_open", "settings_report_copy", "settings_report_done", "settings_report_failed",
            "settings_info", "settings_info_note", "settings_info_copy", "settings_info_copied",
            "settings_feedback_links", "settings_feedback_links_note", "settings_feedback_text"}
# The 部隊名 each language shows while the stored name is the original マーチウィンド
# (docs/native/fixed-unit-name.md; the name cannot be changed).
UI_KEYS |= {"unit_default_name"}
# The Link Battler series page in front of the リンク screen.
UI_KEYS |= {"link_back", "link_confirm", "link_lead_label", "link_units_label", "link_crew_f91", "link_crew_goshogun", "link_crew_label",
            "link_crew_zambot", "link_hint", "link_joined", "link_keyboard_hint", "link_lead_f91",
            "link_lead_goshogun", "link_lead_zambot", "link_scheduled", "link_series_f91",
            "link_series_goshogun", "link_series_zambot", "link_ticked", "link_title", "link_units_f91",
            "link_units_goshogun", "link_units_zambot"}
UI_KEYS |= {"rule_" + fix.replace("-", "_") for fix in rule_settings.RULE_FIXES}

UI_KEYS |= {'battle_effect_ready', 'battle_effect_uncuttable', 'battle_skill_parry', 'battle_effect_full', 'battle_effects_title', 'battle_skill_holy', 'battle_skill_jammer', 'battle_effect_hit', 'battle_effect_crit', 'battle_effect_remaining', 'battle_effect_inactive', 'battle_effect_strength', 'battle_skill_clone', 'battle_effect_enemy_crit', 'battle_effect_none', 'battle_skill_getter_vision', 'battle_skill_beam_coat', 'battle_skill_mach', 'battle_skill_planet', 'battle_skill_esp', 'battle_skill_enhanced', 'battle_effect_aura_first', 'battle_effect_morale_low', 'battle_skill_newtype', 'battle_skill_dummy', 'battle_effect_threshold', 'battle_effect_evade', 'battle_skill_shield', 'battle_skill_god_shadow', 'battle_effect_sure_hit', 'battle_skill_shungeki', 'battle_skill_aura_barrier', 'battle_skill_fixed_damage', 'battle_effect_active', 'battle_effect_no_attack', 'battle_skill_potential', 'battle_skill_true_mach', 'battle_effects_note', 'battle_effect_heat', 'battle_effect_barrier_first', 'battle_effect_no_skill', 'battle_skill_i_field', 'battle_effect_no_equipment'}

UI_KEYS |= {"mini_enter", "mini_entering", "battle_shield_damage"}
UI_KEYS |= {"intermission_episode", "intermission_hint", "intermission_swap_hint", "intermission_swap_refused"}
# Title ring menu and PRESS START BUTTON, drawn natively (native_sprite.cpp / sprite_text.cpp).
UI_KEYS |= {"title_press_start", "title_start", "title_load", "title_continue", "title_option"}
# The title menu pages (title_page.cpp) and their original/native switch.
UI_KEYS |= {"settings_title_ui", "settings_title_ui_native", "settings_title_ui_original", "settings_title_ui_note",
            "title_load_hint", "title_options_hint", "title_sound_hint", "title_karaoke_hint"}
# Giant Robo's subtitle under its title in the title demo (sprite_text.cpp kDemoWorks).
UI_KEYS |= {"title_demo_giant_robo_subtitle"}
# The settings window's pages, footer and Controls page (frontend.cpp settings_sync; the
# page ids and the functions are the same lists as settings_pages and control_rows there).
SETTINGS_PAGES = ("general", "interface", "rules", "cheats", "saves", "controls", "feedback", "about")
UI_KEYS |= {f"settings_page_{page}" for page in SETTINGS_PAGES}
# The General page's bezel and filter rows (frontend.cpp look_rows, docs/native/bezels-and-filters.md).
UI_KEYS |= {"settings_bezel", "settings_bezel_note", "settings_filter", "settings_filter_note", "settings_filter_scale",
            "settings_filter_scale_note", "settings_look_off", "settings_look_choose", "settings_bezel_mine", "settings_filter_mine",
            "settings_browse_retroarch", "settings_browse_builtin", "settings_browse_open", "settings_browse_up", "settings_browse_empty", "settings_filter_loading",
            "settings_filter_error", "settings_filter_unavailable", "settings_about_librashader"}
# A row the running renderer cannot honour (frontend.cpp renderer_note: the GL renderer).
UI_KEYS |= {"settings_renderer_unsupported", "settings_picture_scale", "settings_picture_scale_note"}
UI_KEYS |= {f"settings_picture_scale_{n}" for n in (0, 1, 2, 3)}
UI_KEYS |= {f"settings_filter_scale_{n}" for n in (1, 2, 4, 0)}
# The Cheats page (frontend.cpp cheats_page; the switch ids are cheats.hpp catalog).
UI_KEYS |= {"cheats_note", "cheat_levels", "cheat_levels_note", "cheat_levels_open", "cheat_levels_close", "cheat_levels_away"}
UI_KEYS |= {f"cheat_{switch}" for switch in ("funds", "parts", "slots", "moves", "en", "sp", "morale", "damage")}
UI_KEYS |= {"cheat_level_base", "cheat_level_base_note"} | {f"cheat_level_base_{mode}" for mode in ("original", "party", "curve")}
UI_KEYS |= {f"cheat_{row}{part}" for row in ("exp", "money") for part in ("", "_note")} \
    | {f"cheat_{row}_{mode}" for row in ("exp", "money") for mode in ("x1", "x1.5", "x2", "x3", "x5", "x10")}
UI_KEYS |= {"cheat_morale_cap", "cheat_morale_cap_note"} | {f"cheat_morale_cap_{cap}" for cap in ("150", "200", "300", "999")}
# The Controls page's functions (frontend.cpp control_rows): controls_row_<id>.
CONTROL_ROWS = ("a", "b", "start", "l", "r", "aux_left", "aux_right", "c_left", "c_up", "c_down", "c_right", "animation", "settings",
                "language", "images", "speed", "quick_load", "title_return", "screenshot", "pause", "d_up", "d_down", "d_left", "d_right", "z")
UI_KEYS |= {f"controls_row_{row}" for row in CONTROL_ROWS}
UI_KEYS |= {"settings_close", "settings_hint", "settings_hint_pad", "settings_presets", "settings_about_version",
            "settings_about_font", "settings_about_prompts_title", "settings_about_prompts",
            "settings_about_korean_title", "settings_about_korean"}
# The Controls page's remapping (frontend.cpp controls_page).
UI_KEYS |= {"controls_cancel", "controls_capture", "controls_capture_note", "controls_controller", "controls_detected", "controls_fixed", "controls_fixed_list", "controls_keyboard", "controls_keyboard_note", "controls_list_note", "controls_no_pad", "controls_reserved", "controls_reset"}
# The touch layout screen (frontend.cpp touch_edit_bar).
UI_KEYS |= {"settings_touch_layout", "settings_touch_layout_note", "settings_touch_layout_open", "touch_edit_hint", "touch_edit_save", "touch_edit_cancel", "touch_edit_reset",
            "touch_edit_ask_save", "touch_edit_ask_cancel", "touch_edit_ask_reset", "touch_edit_yes", "touch_edit_no", "touch_edit_all", "touch_edit_dpad",
            "touch_edit_grid", "touch_edit_fold", "touch_edit_unfold"}
UI_KEYS |= {"settings_touch_opacity", "settings_touch_opacity_note", "settings_touch_opacity_hidden", "settings_save_export_note_android", "settings_save_export_choose",
            "settings_save_export_saved", "settings_save_export_cancelled", "settings_save_export_failed"}
# The MOD page on Android and the Switch (frontend.cpp mod_installed_page): the inbox folder, the file picker, the SD card folder.
UI_KEYS |= {"mod_install_note_android", "mod_install_note_android_none", "mod_install_note_switch", "mod_pick_row", "mod_pick_row_note", "mod_pick_row_note_none",
            "mod_pick", "mod_refresh", "mod_pick_failed"}
# The Saves page's player folder on Android (frontend.cpp saves_page, PlayerFolder.java).
UI_KEYS |= {"settings_save_folder", "settings_save_folder_note", "settings_save_folder_choose", "settings_save_folder_change",
            "settings_save_folder_none", "settings_save_import_no_folder"}
# Battle HUD banners and response badges drawn natively (sprite_text.cpp).
UI_KEYS |= {"hud_counter", "hud_defend", "hud_evade", "hud_shield_defense", "hud_critical", "hud_dummy"}
UI_KEYS |= {"upgrade_list_hint", "upgrade_list_hint_pages", "upgrade_stats_hint", "upgrade_confirm_hint", "upgrade_weapon_confirm_hint", "upgrade_message_hint", "upgrade_weapons_hint", "upgrade_weapons_hint_pages", "funds_edit_hint", "upgrade_cap_original", "upgrade_refitted",
            "upgrade_unified_title", "upgrade_unified_level", "upgrade_unified_ask", "upgrade_unified_none", "upgrade_unified_hint", "upgrade_unified_hint_pages",
            "settings_weapon_upgrade", "settings_weapon_upgrade_unified", "settings_weapon_upgrade_single", "settings_weapon_upgrade_note"}
UI_KEYS |= {"parts_list_hint", "parts_list_hint_pages", "parts_slots_hint", "parts_inventory_hint", "parts_holders_hint", "parts_free", "parts_equipped_count"}
UI_KEYS |= {"ability_list_hint", "ability_unit_hint", "ability_weapons_hint", "ability_pilot_hint",
            "ability_combo", "ability_combo_with", "ability_combo_forms", "ability_combo_pilots", "ability_combo_sep", "ability_combo_range"}
UI_KEYS |= {"swap_list_hint", "swap_confirm_hint"}
UI_KEYS |= {"save_choice_hint", "save_slots_hint", "save_confirm_hint", "save_message_hint",
            "save_slots_hint_pages", "title_load_hint_pages", "save_cartridge",
            "save_slots_hint_delete", "title_load_hint_delete",
            "save_auto", "save_auto_turn", "save_turn", "save_delete",
            "settings_autosave", "settings_autosave_intermission", "settings_autosave_intermission_note", "settings_autosave_note", "settings_autosave_off", "settings_autosave_on", "settings_autosave_turn", "settings_autosave_turn_note", "settings_save_export", "settings_save_export_button", "settings_save_export_note", "settings_save_exported", "settings_save_import", "settings_save_import_confirm", "settings_save_import_damaged", "settings_save_import_note", "settings_save_import_refresh", "settings_save_import_slot", "settings_save_import_unknown", "settings_save_import_warning", "settings_save_imported", "settings_saves_off"}

# Battle confirmation labels share the same immutable locale catalog.
UI_KEYS |= {'battle_cuttable', 'battle_target_barrier', 'battle_barrier_non_beam', 'battle_parry', 'battle_clone', 'battle_clone_morale', 'battle_barrier_absorbed', 'battle_critical_damage', 'battle_damage_note', 'battle_barrier_en_low', 'battle_barrier_broken', 'battle_shield', 'battle_sure_hit', 'battle_defense_note', 'battle_damage', 'battle_uncuttable', 'battle_barrier_reduced', 'battle_barrier_first'}
UI_KEYS |= {
    "battle_spirits",
    "battle_spirit_ready",
    "battle_spirit_sp",
    "battle_spirit_unavailable",
    "battle_spirit_map",
    "battle_spirit_back",
    "battle_spirit_switch",
    "battle_spirit_hint", "battle_damage_if_hit", "battle_first", "battle_second",
    "battle_first_player", "battle_first_enemy", "battle_phase_enemy", "battle_phase_player", "battle_barrier",
    "battle_ammo", "battle_animation", "battle_attacker", "battle_back",
    "battle_change_weapon", "battle_confirm", "battle_cost", "battle_counter",
    "battle_crit_mod", "battle_critical", "battle_critical_note", "battle_damage",
    "battle_damage_note", "battle_defend", "battle_defender", "battle_evade", "battle_guard_switch",
    "battle_hint", "battle_hit", "battle_hit_mod", "battle_modifiers",
    "battle_morale", "battle_none", "battle_off", "battle_on",
    "battle_response", "battle_response_hint", "battle_title", "battle_weapon",
}
# Controller versions of the key hints ("_pad"), shown after controller input (Steam Deck).
PAD_HINT_KEYS = {"settings_open", "controls", "history_controls", "select_keyboard_hint", "review_keyboard_hint", "random_keyboard_hint", "link_keyboard_hint", "battle_hint", "title_load_hint", "title_options_hint", "title_sound_hint", "title_karaoke_hint", "intermission_hint", "intermission_swap_hint", "upgrade_list_hint", "upgrade_list_hint_pages", "upgrade_stats_hint", "upgrade_confirm_hint", "upgrade_weapon_confirm_hint", "upgrade_message_hint", "upgrade_weapons_hint", "upgrade_weapons_hint_pages", "upgrade_unified_hint", "upgrade_unified_hint_pages", "parts_list_hint", "parts_list_hint_pages", "parts_slots_hint", "parts_inventory_hint", "parts_holders_hint", "ability_list_hint", "ability_unit_hint", "ability_weapons_hint", "ability_pilot_hint", "swap_list_hint", "swap_confirm_hint", "save_choice_hint", "save_slots_hint", "save_confirm_hint", "save_message_hint", "funds_edit_hint", "save_slots_hint_pages", "title_load_hint_pages", "save_slots_hint_delete", "title_load_hint_delete"}
UI_KEYS |= {key + "_pad" for key in PAD_HINT_KEYS}


def layered_locale(documents: dict[str, dict], locale: str) -> dict:
    """A locale's document as the importers compile it. One with a "fallback" (Korean on
    English, docs/design/korean.md) starts from that locale's labels and records, so what
    it leaves out reads as the fallback, not as Japanese."""
    document = documents[locale]
    fallback = document.get("fallback")
    if fallback is None:
        return document
    if fallback == locale or fallback not in documents or "fallback" in documents[fallback]:
        raise ValueError(f"{locale}: fallback {fallback!r} is not a registered locale of its own")
    base = documents[fallback]
    own = {entry["key"] for entry in document["entries"]}
    entries = [entry for entry in base["entries"] if entry["key"] not in own] + document["entries"]
    return {**document, "ui": {**base["ui"], **document["ui"]}, "entries": entries}


def load_profile(path: Path, *, locale: str | None = None, images: str | None = None) -> dict:
    profile = json.loads(path.read_text())
    if profile.get("schema") != "srw64.play-profile.v1" or profile.get("baseline") != "srw64-jp-rev0":
        raise ValueError("Unsupported play profile/baseline")
    if profile.get("gameplay_mods") != []:
        raise ValueError("Gameplay mods are not enabled by this presentation milestone")
    p = profile["presentation"]
    if locale is not None:
        p["locale"] = locale
    if images is not None:
        p["images"] = images
    if p["images"] not in ("original", "hd") or p["model_5600"] not in ("original", "waterdrop"):
        raise ValueError("Invalid image or model mode")
    if type(p["resolution_scale"]) is not int or not 1 <= p["resolution_scale"] <= 8:
        raise ValueError("Resolution scale must be in 1..8")
    if type(p["font_size"]) is not int or not 10 <= p["font_size"] <= 18:
        raise ValueError("Font size must be in 10..18")
    if p["locale"] not in profile["locales"] or "ja" not in profile["locales"]:
        raise ValueError("Requested locale or Japanese fallback is not registered")
    return profile


def prepare_profile(root: Path, profile: dict, rom: Path, output: Path) -> dict:
    sources, hashes, glyphs = source_catalog(root, rom)
    p = profile["presentation"]
    locale_path = inside(root, profile["locales"][p["locale"]])
    documents = {locale: json.loads(inside(root, relative).read_text()) for locale, relative in profile["locales"].items()}
    language = layered_locale(documents, p["locale"])
    japanese = documents["ja"]
    if language["locale"] != p["locale"] or japanese["locale"] != "ja":
        raise ValueError("Locale registry identity mismatch")
    entries = compile_locale(language, sources, hashes)
    from .coverage import locale_coverage
    coverage = {}
    locale_options = []
    locale_catalogs = {}
    for locale in profile["locales"]:
        document = layered_locale(documents, locale)
        if document["locale"] != locale:
            raise ValueError("Locale registry identity mismatch")
        compiled = entries if locale == p["locale"] else compile_locale(document, sources, hashes)
        labels = {**japanese["ui"], **document["ui"]}
        if set(labels) != UI_KEYS or any(not isinstance(value, str) or not value for value in labels.values()):
            raise ValueError("Missing or invalid native UI strings")
        locale_catalogs[locale] = {"config": {"font": document["font"], "locale": locale,
            "font_size": p["font_size"], "mode": "replace", **({"fallback": document["fallback"]} if "fallback" in document else {}),
            **({"region": document["region"]} if "region" in document else {})},
            "entries": compiled, "ui": labels, "catalog_sha256": sha(inside(root, profile["locales"][locale]).read_bytes())}
        coverage[locale] = locale_coverage(document, sources, compiled, UI_KEYS)
        locale_options.append({"locale": locale, "label": document.get("display_name", locale),
                               "translated": len(compiled), "source": len(sources),
                               "reviewed": coverage[locale]["reviewed_records"]})
    ui = {**japanese["ui"], **language["ui"]}
    if set(ui) != UI_KEYS or any(not isinstance(value, str) or not value for value in ui.values()):
        raise ValueError("Missing or invalid native UI strings")
    output.mkdir(parents=True, exist_ok=False)
    from .name_assets import prepare_name_assets
    art = None
    art_sha = None
    hd_portrait = None
    hd_unit = None
    unavailable_reason = None
    try:
        art_path = inside(root, profile["art_pack"])
        art_bytes = art_path.read_bytes()
        art = compile_art(root, json.loads(art_bytes), output / "art", maps_in_place=True)
        hd_portrait = portrait_lookup(output / "art", output / "portraits")
        hd_unit = unit_lookup(output / "art")
        art_sha = sha(art_bytes)
        name_assets = prepare_name_assets(rom.read_bytes(), output / "name-entry", hd_portrait=hd_portrait)
    except FileNotFoundError as error:
        if p["images"] != "original":
            raise
        unavailable_reason = f"Missing HD resource: {error.filename}"
        art = None
        name_assets = prepare_name_assets(rom.read_bytes(), output / "name-entry")
    data = {"schema": "srw64.native-dialogue-data.v2", "config": {
        "font": language["font"], "locale": p["locale"], "font_size": p["font_size"], "mode": "replace"},
        "entries": entries, "source_entries": sources, "glyphs": glyphs, "ui": ui,
        "locale_options": locale_options, "locale_catalogs": locale_catalogs,
        "rom_sha256": sha(rom.read_bytes()), "catalog_sha256": sha(locale_path.read_bytes()),
        "sources": {relative: sha(inside(root, relative).read_bytes()) for relative in profile["locales"].values()}}
    from .battle_assets import prepare_battle_assets
    data["battle_assets"] = prepare_battle_assets(root, rom.read_bytes(), output / "battle", hd_portrait, hd_unit)
    data["name_entry_assets"] = name_assets
    (output / "coverage.json").write_text(json.dumps(coverage, ensure_ascii=False, indent=2) + "\n")
    dialogue = output / "dialogue.json"
    dialogue.write_text(json.dumps(data, ensure_ascii=False) + "\n")
    result = {"schema": "srw64.prepared-profile.v1", "profile": profile,
              "rom_sha256": data["rom_sha256"], "dialogue": {"path": str(dialogue), "sha256": sha(dialogue.read_bytes())},
              "art": art, "art_source_sha256": art_sha,
              "hd_available": art is not None, "hd_unavailable_reason": unavailable_reason,
              "coverage": {"path": str(output / "coverage.json"), "sha256": sha((output / "coverage.json").read_bytes())},
              "source_records": len(sources), "translated_records": len(entries)}
    (output / "profile.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
    return result
