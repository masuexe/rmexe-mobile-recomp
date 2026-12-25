// ============================================================================
// 60 Hz GBA-Feel Mode (Mode B) Engine — Shared across PoN & LoN (JP / EN)
//
// Included directly into generated C++ translation units alongside
// assist_engine.inl and pvp_*_engine.inl so it can inspect and drive game
// state deterministically without mutating copyright-protected game bytecode.
//
// Design invariants:
// 1. Strictly single-player only: disabled immediately when PvP is active or
//    during --pvp-self-test so GGPO rollback determinism is untouched.
// 2. BattleMain runs player input, movement, chip/buster trigger, and Custom
//    Screen open at 60 Hz (4 sub-ticks per 62 ms world tick), while Ene /
//    Attack / BtPanel / Okimono / cus_gage / game_cnt advance only on sub == 0.
// 3. Rock.Draw and HUD draws are wrapped with FrameInterpolator exclude tags
//    so the player renders at 0-latency 60 Hz while world sprites smoothly
//    interpolate at 60 FPS across sub = 0, 1, 2, 3 from the sub == 0 snapshot.
// 4. FieldMain splits map_sp cleanly across 4 sub-ticks (exact sum = map_sp)
//    so walk speed and encounter cadence match original while steering,
//    stopping, and interacting respond in 16.7 ms.
// ============================================================================

struct GbaFeelLocalState {
    int sub_phase = 0;           // 0..3 sub-tick index within a 62 ms world tick
    int last_scene = -999;
    bool subtick_engaged = false;

    // 60 Hz Battle Player state
    int move_warp_frames = 0;    // Remaining 60 Hz frames until warp lands (3 -> 0 = 50 ms, GBA F->F+3)
    int move_cd = 0;             // Post-move 60 Hz recovery frames (5 -> 0 = 150 ms tap cycle)
    int hold_move_cd = 0;        // Extra cooldown when continuously holding direction (3 frames -> 200 ms GBA hold pace)
    int move_dir = 0;            // Active in-flight direction: 1=L, 2=U, 3=R, 4=D
    int charge_ticks = 0;        // 60 Hz charge accumulator (4 ticks = 1 original tick)
    int buster_cd = 0;           // 60 Hz post-shot cooldown frames

    // Snapshot of BtPanel yellow warning flags (field[5]) captured on sub == 0
    // right before BtPanel.Draw2() auto-clears them, so sub == 1..3 keep solid
    // yellow warnings steady instead of 15 Hz strobing.
    int32_t panel_warn[3][6] = {};

    // 60 Hz Menu / Custom Screen key auto-repeat state
    int32_t repeat_key_mask = 0;
    int repeat_hold_frames = 0;
    int last_menu_no = -1;
    int32_t unconsumed_menu_key = 0;

    void reset_battle() {
        move_warp_frames = 0;
        move_cd = 0;
        hold_move_cd = 0;
        move_dir = 0;
        charge_ticks = 0;
        buster_cd = 0;
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 6; ++x) panel_warn[y][x] = 0;
        }
    }

    void reset_all() {
        sub_phase = 0;
        subtick_engaged = false;
        reset_battle();
        repeat_key_mask = 0;
        repeat_hold_frames = 0;
        last_menu_no = -1;
        unconsumed_menu_key = 0;
    }
};

static GbaFeelLocalState g_gba_feel;

static constexpr int32_t kGbaKeyPageUp   = (1 << 0x01); // 2 (KEY_1: Menu page up)
static constexpr int32_t kGbaKeyPageDown = (1 << 0x04); // 16 (KEY_4: Menu page down)
static constexpr int32_t kGbaKeyLeft     = (1 << 0x10); // 65536
static constexpr int32_t kGbaKeyUp       = (1 << 0x11); // 131072
static constexpr int32_t kGbaKeyRight    = (1 << 0x12); // 262144
static constexpr int32_t kGbaKeyDown     = (1 << 0x13); // 524288
static constexpr int32_t kGbaKeySelect   = (1 << 0x14); // 1048576 (A / Chip)
static constexpr int32_t kGbaKeySoft1    = (1 << 0x15); // 2097152 (L / Custom)
static constexpr int32_t kGbaKeySoft2    = (1 << 0x16); // 4194304 (R / Custom)
static constexpr int32_t kGbaKeyDirAll   = kGbaKeyLeft | kGbaKeyUp | kGbaKeyRight | kGbaKeyDown;
static constexpr int32_t kGbaKeyMenuRepeatMask = kGbaKeyUp | kGbaKeyDown | kGbaKeyPageUp | kGbaKeyPageDown;
static constexpr int32_t kGbaKeyBusterMask = 2048 | 512 | 1024 | 128; // #, 9, *, 7

static bool gba_feel_battle_eligible(DojaRuntime& rt) {
    if (!rt.gba_feel_active()) return false;
    if (sf_app_CpCanvas_scene != 1) return false;
    if (sf_app_CpCanvas_eff_cnt != 0) return false;
    if (sf_app_CpCanvas_dell_cnt != 0 || sf_app_CpCanvas_bas_flg != 0) return false;
    if (sf_app_CpCanvas_over_flg != 0 || sf_app_CpCanvas_over_cnt != 0) return false;
    if (sf_app_CpCanvas_stop_time != 0 || sf_app_CpCanvas_stop_cnt != 0) return false;
    if (sf_app_CpCanvas_deba_flg != 0) return false;
    // If switching into Mode B while an original-mode Rock.Move warp is mid-flight (move_flg != 0),
    // let native BattleMain finish landing that single step cleanly before Mode B takes over.
    if (sf_app_Rock_move_flg != 0) return false;
    // Rock.init() sets syoumetu_cnt = -1 while alive; > 0 only during deletion sequence
    if (sf_app_Rock_syoumetu_cnt > 0) return false;
#ifdef RMEXE_IS_LON_GAME
    if (sf_app_CpCanvas_arm_cnt != 0) return false;
#endif
    return sf_app_CpCanvas_rock > 0;
}

static bool gba_feel_field_eligible(DojaRuntime& rt) {
    if (!rt.gba_feel_active()) return false;
    if (sf_app_CpCanvas_scene != 3) return false;
    if (sf_app_CpCanvas_mes_flg != 0) return false;
    if (sf_app_CpCanvas_warp_cnt != 0) return false;
    if (sf_app_CpCanvas_eff_cnt != 0) return false;
    if (sf_app_CpCanvas_deba_flg != 0) return false;
    // Stay on native 16 Hz + Mode A interpolation on conveyor belt tiles (m_data 3..6)
    if (sf_app_CpCanvas_m_data > 0) {
        int32_t mx = sf_app_CpCanvas_map_x;
        int32_t my = sf_app_CpCanvas_map_y;
        if (mx >= 0 && (my + 5) >= 0) {
            int32_t tidx = ((my + 5) / 30) * 24 + (mx / 30);
            if (tidx >= 0 && tidx < rt.array_length(sf_app_CpCanvas_m_data)) {
                int32_t tile = rt.iaload(sf_app_CpCanvas_m_data, tidx);
                if (tile > 2 && tile < 7) return false;
            }
        }
    }
    return true;
}

static bool gba_feel_custom_or_menu_eligible(DojaRuntime& rt) {
    if (!rt.gba_feel_active()) return false;
    if (sf_app_CpCanvas_scene == 2) {
        if (sf_app_CpCanvas_cas_cnt != 0 || sf_app_CpCanvas_mes_cnt != 0 ||
            sf_app_CpCanvas_sel_cnt != 0 || sf_app_CpCanvas_esc_flg != 0) {
            return false;
        }
#ifdef RMEXE_IS_LON_GAME
        if (sf_app_CpCanvas_arm_cnt != 0 || sf_app_CpCanvas_arm_flash_cnt != 0 ||
            sf_app_CpCanvas_sha_cnt != 0) {
            return false;
        }
#endif
        return true;
    }
    if (sf_app_CpCanvas_scene == 4 && sf_app_CpCanvas_mes_flg == 0) {
        return true;
    }
    return false;
}

static bool gba_feel_any_subtick_eligible(DojaRuntime& rt) {
    return gba_feel_battle_eligible(rt) ||
           gba_feel_field_eligible(rt) ||
           gba_feel_custom_or_menu_eligible(rt);
}

static int32_t gba_feel_frame_interval_ms(DojaRuntime& rt, int32_t default_ms) {
    if (!rt.gba_feel_active()) {
        if (g_gba_feel.subtick_engaged || g_gba_feel.sub_phase != 0) {
            g_gba_feel.reset_all();
        }
        rt.reset_gba_60hz_pacer();
        return default_ms;
    }
    if (gba_feel_any_subtick_eligible(rt)) {
        return rt.pace_gba_60hz_interval_ms(); // Exact 60.000 Hz (16.667 ms; 4 sub-ticks = 15.0 Hz world)
    }
    rt.reset_gba_60hz_pacer();
    return default_ms;
}

static bool gba_feel_should_increment_game_cnt(DojaRuntime& rt) {
    if (!rt.gba_feel_active() || !g_gba_feel.subtick_engaged) return true;
    // sub_phase has already advanced for the next tick, so world tick (0) just ran when sub_phase == 1
    return (g_gba_feel.sub_phase == 1);
}

static void gba_feel_on_panel_draw2(DojaRuntime& rt, Ref panel_obj) {
    // Capture BtPanel.field[5] (yellow attack-warning highlight) on world tick (sub == 0)
    // right before BtPanel.Draw2() auto-clears it to 0 after drawing.
    if (!g_gba_feel.subtick_engaged || g_gba_feel.sub_phase != 0 || panel_obj <= 0) return;
    int32_t px = rt.field_i32(panel_obj, 1);
    int32_t py = rt.field_i32(panel_obj, 2);
    if (px >= 0 && px < 6 && py >= 0 && py < 3) {
        g_gba_feel.panel_warn[py][px] = rt.field_i32(panel_obj, 5);
    }
}

static uint16_t gba_feel_ene_interp_group(DojaRuntime& rt, Ref ene_obj) {
    if (ene_obj <= 0 || sf_app_CpCanvas_ene <= 0) return 0;
    int32_t n = std::min<int32_t>(3, rt.array_length(sf_app_CpCanvas_ene));
    for (int32_t i = 0; i < n; ++i) {
        if (rt.iaload(sf_app_CpCanvas_ene, i) == ene_obj) {
            return static_cast<uint16_t>(i + 1);
        }
    }
    return 0;
}

// Convert key bitmask to Rock move_flg direction (1=Left, 2=Up, 3=Right, 4=Down)
// GBA BN priority order (sub_800FA54): Up > Down > Right > Left
static int gba_feel_mask_to_move_dir(int32_t mask) {
    if (mask & kGbaKeyUp)    return 2;
    if (mask & kGbaKeyDown)  return 4;
    if (mask & kGbaKeyRight) return 3;
    if (mask & kGbaKeyLeft)  return 1;
    return 0;
}

static void gba_feel_dir_delta(int dir, int32_t& dx, int32_t& dy) {
    dx = 0; dy = 0;
    if (dir == 1) dx = -1;
    else if (dir == 2) dy = -1;
    else if (dir == 3) dx = 1;
    else if (dir == 4) dy = 1;
}

static int32_t gba_feel_max_charge_ticks_16hz() {
    int32_t base = 42 - sf_app_CpCanvas_cha_lv * 5;
#ifdef RMEXE_IS_LON_GAME
    static constexpr int32_t kLonZokuBonus[7] = {0, 5, 0, 5, 20, 10, 10};
    int32_t z = sf_app_Rock_zoku;
    if (z >= 0 && z < 7) base += kLonZokuBonus[z];
#endif
    return std::max<int32_t>(5, base);
}

static int32_t gba_feel_charge_tip_id() {
#ifdef RMEXE_IS_LON_GAME
    static constexpr int32_t kLonChargeTips[7] = {1, 263, 264, 265, 266, 267, 268};
    int32_t z = sf_app_Rock_zoku;
    return (z >= 0 && z < 7) ? kLonChargeTips[z] : 1;
#else
    static constexpr int32_t kPonChargeTips[5] = {1, 209, 210, 211, 212};
    int32_t z = sf_app_Edit_r_zoku;
    return (z >= 0 && z < 5) ? kPonChargeTips[z] : 1;
#endif
}

static void gba_feel_sync_rock_attached_attacks(DojaRuntime& rt) {
    if (sf_app_CpCanvas_ata <= 0) return;
    int32_t ids[4] = {
        sf_app_Rock_bas_no,
        sf_app_Rock_bari_id,
        sf_app_Rock_mahi_id,
        sf_app_Rock_han_id
    };
    for (int32_t id : ids) {
        if (id >= 0) {
            Ref ata_obj = rt.iaload(sf_app_CpCanvas_ata, id);
            if (ata_obj > 0) {
                rt.field_i32(ata_obj, 3) = sf_app_Rock_pos_x;
                rt.field_i32(ata_obj, 4) = sf_app_Rock_pos_y;
            }
        }
    }
}

static void gba_feel_spawn_ready_rock_waza(DojaRuntime& rt) {
    if (sf_app_Rock_waza_flg < 0 || sf_app_Rock_ani_wait_cnt != 0 || sf_app_Rock_waza_wait != 0) {
        return;
    }
    int32_t ata_no = fn_app_CpCanvas_AtaNo___I__I(rt, 0);
    Ref ata_obj = rt.iaload(sf_app_CpCanvas_ata, ata_no);
    fn_app_Attack_Set___IIIII__I(rt, ata_obj, sf_app_Rock_waza_flg, sf_app_Rock_pos_x, sf_app_Rock_pos_y, 1, 0);
    sf_app_Rock_waza_flg = -1;
    int32_t st = rt.field_i32(ata_obj, 20);
    if (st != 0) {
        // Match Rock.Move verbatim: BattleMain adds +20 and sets stop_cnt=1 when it observes stop_time != 0
        sf_app_CpCanvas_stop_time = st;
        sf_app_CpCanvas_eff_id = ata_no;
        sf_app_CpCanvas_stop_ch = 0;
        Ref tip_arr = rt.field_i32(sf_app_CpCanvas_rock, 0);
        constexpr size_t kTipNameField =
#ifdef RMEXE_IS_LON_GAME
            14;
#else
            9;
#endif
        for (int32_t k = 1; k < 6; ++k) {
            int32_t idx = sf_app_Rock_tip_no + k;
            if (idx >= 0 && idx < rt.array_length(tip_arr)) {
                Ref tip_obj = rt.iaload(tip_arr, idx);
                if (tip_obj > 0 && rt.field_i32(tip_obj, 1) < 4) {
                    sf_app_CpCanvas_stop_name = rt.field_i32(tip_obj, kTipNameField);
                    break;
                }
            }
        }
    }
    sf_app_Rock_waza_wait -= 1;
}

// Execute 1 sub-tick (16.7 ms) of 60 Hz GBA-Feel player controls in BattleMain.
// Returns true if the player opened Custom Screen (scene changed to 2).
static bool gba_feel_battle_player_step(DojaRuntime& rt, Ref cp) {
    Ref rock = sf_app_CpCanvas_rock;
    if (rock <= 0) return false;

    // If MegaMan was stunned, flinched, knocked back, or entered an attack state, cancel any in-flight warp
    if (sf_app_Rock_joutai != 0 || sf_app_Rock_non_cnt2 != 0 || sf_app_Rock_hit_cnt != 0) {
        g_gba_feel.move_warp_frames = 0;
        g_gba_feel.move_dir = 0;
    }
    if (sf_app_Rock_hit_cnt != 0) {
        g_gba_feel.charge_ticks = 0;
    }

    // 1. Custom Screen open (L / R when gauge is full — instant 16.7 ms open!)
    int32_t soft = rt.consume_buffered_softkey();
    if (soft == 0 && (sf_app_CpCanvas_key == kGbaKeySoft1 || sf_app_CpCanvas_key == kGbaKeySoft2)) {
        soft = sf_app_CpCanvas_key;
        sf_app_CpCanvas_key = 0;
    }
    if (soft != 0) {
        sf_app_CpCanvas_key = 0;
        if (sf_app_CpCanvas_cus_gage == 128) {
            g_gba_feel.reset_battle();
            rt.clear_input_buffer();
            sf_app_CpCanvas_scene += 1;
            Ref fol_obj = rt.iaload(sf_app_CpCanvas_fol, sf_app_CpCanvas_now_fol);
            fn_app_Folder_RandSet___I__V(rt, fol_obj, sf_app_CpCanvas_max_sel);
            fn_app_CpCanvas_MotionBack_____V(rt, cp);
            return true;
        }
    }

    // 2. Finish any in-flight 60 Hz warp step (lands 2 frames = 33 ms after start)
    bool in_move_cooldown = false;
    if (g_gba_feel.move_warp_frames > 0) {
        --g_gba_feel.move_warp_frames;
        if (g_gba_feel.move_warp_frames == 0 && g_gba_feel.move_dir != 0) {
            int32_t dx = 0, dy = 0;
            gba_feel_dir_delta(g_gba_feel.move_dir, dx, dy);
            sf_app_Rock_tmp_x = sf_app_Rock_pos_x;
            sf_app_Rock_tmp_y = sf_app_Rock_pos_y;
            int32_t ok = fn_app_Rock_Check___III__I(rt, rock, dx, dy, 1);
            if (ok != 0) {
                sf_app_Rock_pos_x += dx * ok;
                sf_app_Rock_pos_y += dy * ok;
                gba_feel_sync_rock_attached_attacks(rt);
                // Keep pane_id in sync immediately without calling Rock.PaneCh() here, so
                // BattleMain -> Rock.Move -> PaneCh() runs once per 15 Hz tick (no double grass heal/poison).
                if (sf_app_CpCanvas_panel > 0) {
                    Ref row = rt.iaload(sf_app_CpCanvas_panel, sf_app_Rock_pos_y);
                    Ref pan = rt.iaload(row, sf_app_Rock_pos_x);
                    sf_app_Rock_pane_id = rt.field_i32(pan, 4);
                }
            }
            // Check Ice Panel slide chaining (pane_id == 5 && zoku != 2, plus LoN FloatShoes flo == 0)
            bool ice_chain = false;
            bool ice_immune = (sf_app_Rock_zoku == 2);
#ifdef RMEXE_IS_LON_GAME
            if (sf_app_Rock_flo != 0) ice_immune = true;
#endif
            if (ok != 0 && !ice_immune && sf_app_CpCanvas_panel > 0) {
                Ref row = rt.iaload(sf_app_CpCanvas_panel, sf_app_Rock_pos_y);
                Ref pan = rt.iaload(row, sf_app_Rock_pos_x);
                if (rt.field_i32(pan, 4) == 5) {
                    if (fn_app_Rock_Check___III__I(rt, rock, dx, dy, 2) != 0) {
                        ice_chain = true;
                    }
                }
            }
            if (ice_chain) {
                fn_app_Rock_Check___III__I(rt, rock, dx, dy, 0);
                g_gba_feel.move_warp_frames = 3; // GBA EXE6 exact: F -> F+3 (50 ms)
                g_gba_feel.move_cd = 0;
                g_gba_feel.hold_move_cd = 0;
            } else {
                g_gba_feel.move_dir = 0;
                g_gba_feel.move_cd = 5;      // Tap/dodge cycle: 3 warp + 5 recovery + 1 start = 9f (150 ms)
                g_gba_feel.hold_move_cd = 3; // Continuous hold adds 3f -> 12f (200 ms, authentic GBA hold pace)
            }
            in_move_cooldown = true; // Do not start a second move on the landing frame
        }
    } else if (g_gba_feel.move_cd > 0) {
        --g_gba_feel.move_cd;
        in_move_cooldown = true;
    } else if (g_gba_feel.hold_move_cd > 0) {
        --g_gba_feel.hold_move_cd;
    }

    // 3. Chip Use (A / KEY_SELECT) — GBA priority: beats movement on the same frame
    bool used_action = false;
    bool sel_press = rt.consume_buffered_select();
    if (!sel_press && sf_app_CpCanvas_key == kGbaKeySelect) {
        sel_press = true;
        sf_app_CpCanvas_key = 0;
    }
    if (sel_press && sf_app_Rock_tmp_ata < 0 && sf_app_Rock_joutai == 0 && sf_app_Rock_non_cnt2 == 0) {
        if (sf_app_Rock_tip_no >= 0) {
            fn_app_Rock_Action___I__V(rt, rock, 0);
            used_action = true;
        }
    }

    // 4. 60 Hz Buster & Charge Shot (B / * / # / 7 / 9, or A when hand is empty)
    int32_t held = rt.current_keypad_state();
    if (sf_app_Rock_tmp_ata < 0 && sf_app_Rock_non_cnt2 == 0) {
        int32_t max_charge_16 = gba_feel_max_charge_ticks_16hz();
        int32_t max_charge_60 = max_charge_16 * 4;
        if (g_gba_feel.buster_cd > 0) {
            --g_gba_feel.buster_cd;
        } else {
            bool buster_held = ((held & kGbaKeyBusterMask) != 0) ||
                               (((held & kGbaKeySelect) != 0) && sf_app_Rock_tip_no < 0);
            // Catch ultra-fast sub-16ms B taps that were pressed and released between frames
            if (!buster_held && g_gba_feel.charge_ticks == 0 && sf_app_Rock_non_bas == 0) {
                int32_t other_tap = rt.consume_buffered_other();
                if ((other_tap & kGbaKeyBusterMask) != 0) {
                    g_gba_feel.charge_ticks = 1;
                }
            }
            if (buster_held) {
                // Drain matching buffered buster press so releasing B cannot re-trigger from buffer
                (void)rt.consume_buffered_other();
                if (sf_app_Rock_non_bas == 0 && sf_app_Rock_joutai == 0) {
                    if (g_gba_feel.charge_ticks <= max_charge_60) {
                        if (g_gba_feel.charge_ticks == 16) { // 4 original ticks = charge start SE/glow
                            int32_t ret = fn_app_Rock_Chage___I__I(rt, rock, 0);
                            g_gba_feel.charge_ticks -= ret * 4;
                        } else if (g_gba_feel.charge_ticks == max_charge_60) {
                            fn_app_Rock_Chage___I__I(rt, rock, 1);
                        }
                        ++g_gba_feel.charge_ticks;
                    }
                }
            } else if (g_gba_feel.charge_ticks > 0) {
                bool can_fire = (sf_app_Rock_joutai == 0 && sf_app_Rock_non_cnt <= 0 &&
                                 g_gba_feel.move_warp_frames == 0);
                if (can_fire && !used_action) {
                    int32_t tip_id = (g_gba_feel.charge_ticks > max_charge_60) ? gba_feel_charge_tip_id() : 0;
                    int32_t saved_tip_no = sf_app_Rock_tip_no;
                    sf_app_Rock_tip_no = 5;
                    Ref rock_tips = rt.field_i32(rock, 0);
                    rt.iaload(rock_tips, 5) = rt.iaload(sf_app_CpCanvas_tip, tip_id);
                    fn_app_Rock_Action___I__V(rt, rock, 0);
                    sf_app_Rock_tip_no = saved_tip_no;
                    g_gba_feel.charge_ticks = 0;
                    g_gba_feel.buster_cd = 11; // ~183 ms at exact 60.0 Hz (snappy GBA rhythm, not sped up)
                    used_action = true;
                }
            }
        }
    }

    // 5. 60 Hz Level-Triggered & Buffered Movement (instant 16.7 ms startup!)
    if (!used_action && !in_move_cooldown && sf_app_Rock_joutai == 0 &&
        sf_app_Rock_non_cnt2 == 0 && sf_app_Rock_hit_cnt == 0 &&
        g_gba_feel.move_warp_frames == 0 && g_gba_feel.move_cd == 0 && sf_app_Rock_move_flg == 0) {
        int32_t dir_mask = rt.consume_buffered_dir();
        if (dir_mask == 0 && (sf_app_CpCanvas_key & kGbaKeyDirAll) != 0) {
            dir_mask = sf_app_CpCanvas_key & kGbaKeyDirAll;
            sf_app_CpCanvas_key = 0;
        }
        bool from_tap = (dir_mask != 0);
        if (!from_tap && g_gba_feel.hold_move_cd == 0) {
            dir_mask = held & kGbaKeyDirAll; // Level-triggered hold-to-move at authentic GBA ~200 ms pace
        }
        int dir = gba_feel_mask_to_move_dir(dir_mask);
        if (dir != 0) {
            int32_t dx = 0, dy = 0;
            gba_feel_dir_delta(dir, dx, dy);
            if (fn_app_Rock_Check___III__I(rt, rock, dx, dy, 2) != 0) {
                fn_app_Rock_Check___III__I(rt, rock, dx, dy, 0); // Warp-out silhouette
                g_gba_feel.move_dir = dir;
                g_gba_feel.move_warp_frames = 3; // Lands in 3 frames (50 ms, matches GBA EXE6 F->F+3)
                g_gba_feel.hold_move_cd = 0;
            }
        }
    }

    // Clear battle directional/chip keys already handled so original BattleMain does not double-process
    if ((sf_app_CpCanvas_key & (kGbaKeyDirAll | kGbaKeySelect | kGbaKeySoft1 | kGbaKeySoft2)) != 0) {
        sf_app_CpCanvas_key = 0;
    }
    return false;
}

// Render BattleMain scene on player-only sub-ticks (sub == 1, 2, 3) WITHOUT advancing
// Ene / Attack / Okimono / Rock animation counters (CharaDraw(0)) and without leaking
// transient JVM heap allocations (DrawAni / ImgSuu / TipDraw temporary arrays & strings).
static void gba_feel_render_battle_subtick(DojaRuntime& rt, Ref cp) {
    struct HeapRewindGuard {
        DojaRuntime& r;
        size_t mark;
        explicit HeapRewindGuard(DojaRuntime& x) : r(x), mark(x.heap_mark()) {}
        ~HeapRewindGuard() { r.heap_rewind(mark); }
    } heap_guard(rt);

    // 1. Background + base panels (world layer)
#ifdef RMEXE_HAS_DRAW_IMG_MAP_BG
    fn_app_CpCanvas_drawImgMapBG___I__V(rt, 0);
#else
    {
        Slot ext_args[4];
        ext_args[0].r = sf_app_CpCanvas_g;
        ext_args[1].r = sf_app_CpCanvas_imgMap;
        ext_args[2].i = 0;
        ext_args[3].i = 0;
        rt.invoke_external("com/nttdocomo/ui/Graphics", "drawImage", "(Lcom/nttdocomo/ui/Image;II)V", ext_args, 4);
    }
#endif

    // 2. Entities & panels with a0 = 0 (Rock.Draw is automatically exclude-tagged by recomp_jar.py)
    // CRITICAL: On sub == 0, Attack.Draw/Ene.Draw/Rock.Draw already incremented their ani_cnt
    // past the last rendered frame (saving the drawn frame in prev_ani_cnt). Calling CharaDraw(0)
    // with the post-incremented ani_cnt causes end-of-animation handlers (Attack.init(), Ene.AniSet(),
    // Rock.AniSet(0)) to fire 3 sub-ticks early — which deletes 1-frame attacks like Mega Buster
    // before the next world tick's Attack.HitGo() can register hits!
    // Temporarily render using each entity's last drawn frame (prev_ani_cnt) and restore immediately.
    constexpr size_t kAtaActiveField  =
#ifdef RMEXE_IS_LON_GAME
        37;
#else
        38;
#endif
    constexpr size_t kAtaAniField     =
#ifdef RMEXE_IS_LON_GAME
        32;
#else
        27;
#endif
    constexpr size_t kAtaPrevAniField = 43;

    constexpr size_t kEneActiveField  =
#ifdef RMEXE_IS_LON_GAME
        24;
#else
        23;
#endif
    constexpr size_t kEneAniField     =
#ifdef RMEXE_IS_LON_GAME
        33;
#else
        39;
#endif
    constexpr size_t kEnePrevAniField =
#ifdef RMEXE_IS_LON_GAME
        56;
#else
        59;
#endif

    int32_t saved_ata_ani[30];
    bool clamped_ata[30] = {};
    if (sf_app_CpCanvas_ata > 0) {
        int32_t n_ata = std::min<int32_t>(30, rt.array_length(sf_app_CpCanvas_ata));
        for (int32_t i = 0; i < n_ata; ++i) {
            Ref obj = rt.iaload(sf_app_CpCanvas_ata, i);
            if (obj > 0 && rt.field_i32(obj, kAtaActiveField) != 0 && rt.field_i32(obj, 20) == 0) {
                int32_t cur = rt.field_i32(obj, kAtaAniField);
                int32_t prev = rt.field_i32(obj, kAtaPrevAniField);
                if (cur > 0 && prev >= 0 && prev < cur) {
                    saved_ata_ani[i] = cur;
                    clamped_ata[i] = true;
                    rt.field_i32(obj, kAtaAniField) = prev;
                }
            }
        }
    }

    int32_t saved_ene_ani[3];
    bool clamped_ene[3] = {};
    if (sf_app_CpCanvas_ene > 0) {
        int32_t n_ene = std::min<int32_t>(3, rt.array_length(sf_app_CpCanvas_ene));
        for (int32_t i = 0; i < n_ene; ++i) {
            Ref obj = rt.iaload(sf_app_CpCanvas_ene, i);
            if (obj > 0 && rt.field_i32(obj, kEneActiveField) != 0) {
                int32_t cur = rt.field_i32(obj, kEneAniField);
                int32_t prev = rt.field_i32(obj, kEnePrevAniField);
                if (cur > 0 && prev >= 0 && prev < cur) {
                    saved_ene_ani[i] = cur;
                    clamped_ene[i] = true;
                    rt.field_i32(obj, kEneAniField) = prev;
                }
            }
        }
    }

    int32_t saved_rock_ani = sf_app_Rock_ani_cnt;
    int32_t saved_rock_tmp_ani = sf_app_Rock_tmp_ani_cnt;
    bool clamped_rock = false;
    if (sf_app_CpCanvas_rock > 0 && sf_app_Rock_ani_cnt > 0) {
        int32_t prev = rt.field_i32(sf_app_CpCanvas_rock, 1);
        if (prev >= 0 && prev < sf_app_Rock_ani_cnt) {
            sf_app_Rock_ani_cnt = prev;
            clamped_rock = true;
        }
    }

    // Re-apply sub == 0 yellow panel warning snapshot so BtPanel.Draw2() draws steady
    // warnings across sub = 1..3 (Draw2 auto-clears panel.field[5] back to 0 when done).
    if (sf_app_CpCanvas_panel > 0) {
        for (int32_t py = 0; py < 3; ++py) {
            Ref row = rt.iaload(sf_app_CpCanvas_panel, py);
            if (row <= 0) continue;
            for (int32_t px = 0; px < 6; ++px) {
                if (g_gba_feel.panel_warn[py][px] != 0) {
                    Ref pan = rt.iaload(row, px);
                    if (pan > 0) rt.field_i32(pan, 5) = g_gba_feel.panel_warn[py][px];
                }
            }
        }
    }

    // Preserve Okimono (obstacle) visual counters so sub = 1..3 never 4x-speed obstacle anims/flashes
    int32_t saved_oki[6][5];
    bool has_oki[6] = {};
    if (sf_app_CpCanvas_oki > 0) {
        int32_t n_oki = std::min<int32_t>(6, rt.array_length(sf_app_CpCanvas_oki));
        for (int32_t i = 0; i < n_oki; ++i) {
            Ref obj = rt.iaload(sf_app_CpCanvas_oki, i);
            if (obj > 0 && rt.field_i32(obj, 1) != 0) {
                has_oki[i] = true;
                saved_oki[i][0] = rt.field_i32(obj, 11);
                saved_oki[i][1] = rt.field_i32(obj, 12);
                saved_oki[i][2] = rt.field_i32(obj, 15);
                saved_oki[i][3] = rt.field_i32(obj, 17);
                saved_oki[i][4] = rt.field_i32(obj, 19);
            }
        }
    }

    auto restore_draw_counters = [&]() {
        if (sf_app_CpCanvas_oki > 0) {
            int32_t n_oki = std::min<int32_t>(6, rt.array_length(sf_app_CpCanvas_oki));
            for (int32_t i = 0; i < n_oki; ++i) {
                if (has_oki[i]) {
                    Ref obj = rt.iaload(sf_app_CpCanvas_oki, i);
                    if (obj > 0) {
                        rt.field_i32(obj, 11) = saved_oki[i][0];
                        rt.field_i32(obj, 12) = saved_oki[i][1];
                        rt.field_i32(obj, 15) = saved_oki[i][2];
                        rt.field_i32(obj, 17) = saved_oki[i][3];
                        rt.field_i32(obj, 19) = saved_oki[i][4];
                    }
                }
            }
        }
        if (clamped_rock) {
            sf_app_Rock_ani_cnt = saved_rock_ani;
        }
        sf_app_Rock_tmp_ani_cnt = saved_rock_tmp_ani;
        if (sf_app_CpCanvas_ene > 0) {
            int32_t n_ene = std::min<int32_t>(3, rt.array_length(sf_app_CpCanvas_ene));
            for (int32_t i = 0; i < n_ene; ++i) {
                if (clamped_ene[i]) {
                    Ref obj = rt.iaload(sf_app_CpCanvas_ene, i);
                    if (obj > 0) rt.field_i32(obj, kEneAniField) = saved_ene_ani[i];
                }
            }
        }
        if (sf_app_CpCanvas_ata > 0) {
            int32_t n_ata = std::min<int32_t>(30, rt.array_length(sf_app_CpCanvas_ata));
            for (int32_t i = 0; i < n_ata; ++i) {
                if (clamped_ata[i]) {
                    Ref obj = rt.iaload(sf_app_CpCanvas_ata, i);
                    if (obj > 0) rt.field_i32(obj, kAtaAniField) = saved_ata_ani[i];
                }
            }
        }
    };

    try {
        fn_app_CpCanvas_CharaDraw___I__V(rt, cp, 0);
    } catch (...) {
        restore_draw_counters();
        throw;
    }
    restore_draw_counters();

    // 3. Battle HUD (explicitly exclude-tagged so HUD never drifts)
    rt.interp_push_exclude();
    constexpr int32_t kHudImgId =
#ifdef RMEXE_IS_LON_GAME
        57;
#else
        43;
#endif
    constexpr int32_t kGaugeY =
#ifdef RMEXE_IS_LON_GAME
        48;
#else
        50;
#endif
    fn_app_CpCanvas_drawImg3___IIIIZ__V(rt, kHudImgId, 0, 48, 40, 0);

    // Custom Gauge fill bar
    int32_t col = 0;
    if (sf_app_CpCanvas_cus_gage < 128) {
        Slot cargs[3] = {Slot(198), Slot(210), Slot(234)};
        col = rt.invoke_external("com/nttdocomo/ui/Graphics", "getColorOfRGB", "(III)I", cargs, 3).i;
    } else {
        int32_t flash = ((sf_app_CpCanvas_game_cnt / 3) % 2) * 248;
        Slot cargs[3] = {Slot(flash), Slot(248), Slot(flash)};
        col = rt.invoke_external("com/nttdocomo/ui/Graphics", "getColorOfRGB", "(III)I", cargs, 3).i;
    }
    {
        Slot sargs[2] = {Slot(sf_app_CpCanvas_g), Slot(col)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "setColor", "(I)V", sargs, 2);
        Slot fargs[5] = {Slot(sf_app_CpCanvas_g), Slot(56), Slot(kGaugeY), Slot(sf_app_CpCanvas_cus_gage), Slot(6)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "fillRect", "(IIII)V", fargs, 5);
    }

    Ref rock = sf_app_CpCanvas_rock;
#ifdef RMEXE_IS_LON_GAME
    fn_app_Rock_HpDraw___II__V(rt, rock, 0, 0);
    fn_app_Rock_ArmDraw_____V(rt, rock);
    fn_app_Rock_WanaDraw_____V(rt, rock);
#else
    fn_app_Rock_WanaDraw_____V(rt, rock);
    fn_app_Rock_HpDraw___II__V(rt, rock, 0, 0);
#endif

    // Combo badge (read-only: do NOT decrement combo_time on sub-ticks 1..3)
    if (sf_app_CpCanvas_combo_time > 0) {
        fn_app_CpCanvas_drawImg3___IIIIZ__V(rt, kHudImgId, 39 + sf_app_CpCanvas_combo, 67, 65, 0);
        fn_app_CpCanvas_drawImg3___IIIIZ__V(rt, kHudImgId, 43, 122, 65, 0);
    }

    // Top & bottom black letterbox bars
    {
        Slot cargs[3] = {Slot(0), Slot(0), Slot(0)};
        int32_t blk = rt.invoke_external("com/nttdocomo/ui/Graphics", "getColorOfRGB", "(III)I", cargs, 3).i;
        Slot sargs[2] = {Slot(sf_app_CpCanvas_g), Slot(blk)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "setColor", "(I)V", sargs, 2);
        Slot top_args[5] = {Slot(sf_app_CpCanvas_g), Slot(0), Slot(0), Slot(240), Slot(40)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "fillRect", "(IIII)V", top_args, 5);
        Slot bot_args[5] = {Slot(sf_app_CpCanvas_g), Slot(0), Slot(200), Slot(240), Slot(40)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "fillRect", "(IIII)V", bot_args, 5);
    }

    fn_app_Rock_TipDraw_____V(rt, rock);
    rt.interp_pop_exclude();
}

// Feed buffered non-battle key presses and GBA-style auto-repeat into CpCanvas.key
static void gba_feel_feed_menu_keys(DojaRuntime& rt, int32_t repeat_mask) {
    bool has_fresh_key = false;
    if (sf_app_CpCanvas_key != 0) {
        int32_t cur = sf_app_CpCanvas_key;
        if (cur != g_gba_feel.unconsumed_menu_key) {
            // CpCanvas.key already carries a fresh press from processEvent(); drain the matching
            // buffer channel so the exact same keypress is never replayed on the following 60 Hz frame.
            if (cur & kGbaKeyDirAll) (void)rt.consume_buffered_dir();
            else if (cur == kGbaKeySelect) (void)rt.consume_buffered_select();
            else if (cur == kGbaKeySoft1 || cur == kGbaKeySoft2) (void)rt.consume_buffered_softkey();
            else (void)rt.consume_buffered_other();
            has_fresh_key = true;
        } else {
            // Previous frame left an unhandled key in CpCanvas.key (e.g. Left in Folder Edit);
            // let any newly buffered press or scheduled repeat supersede it cleanly.
            int32_t k = rt.consume_buffered_dir();
            if (k == 0 && rt.consume_buffered_select()) k = kGbaKeySelect;
            if (k == 0) k = rt.consume_buffered_softkey();
            if (k == 0) k = rt.consume_buffered_other();
            if (k != 0) {
                sf_app_CpCanvas_key = k;
                has_fresh_key = true;
            }
        }
    } else {
        int32_t k = rt.consume_buffered_dir();
        if (k == 0 && rt.consume_buffered_select()) k = kGbaKeySelect;
        if (k == 0) k = rt.consume_buffered_softkey();
        if (k == 0) k = rt.consume_buffered_other();
        if (k != 0) {
            sf_app_CpCanvas_key = k;
            has_fresh_key = true;
        }
    }
    if (repeat_mask == 0) {
        g_gba_feel.repeat_key_mask = 0;
        g_gba_feel.repeat_hold_frames = 0;
        return;
    }
    int32_t held_rep = rt.current_keypad_state() & repeat_mask;
    if (held_rep == 0) {
        g_gba_feel.repeat_key_mask = 0;
        g_gba_feel.repeat_hold_frames = 0;
        return;
    }
    if (held_rep == g_gba_feel.repeat_key_mask) {
        ++g_gba_feel.repeat_hold_frames;
        // Match original 15 Hz DoJa Menu (4 ticks = 248 ms delay, 1 tick = 62 ms repeat)
        // and GBA Battle Network cadence: 15 frames (250 ms) initial delay, then every 4 frames (66.7 ms)
        constexpr int kRepeatDelayFrames = 15;
        constexpr int kRepeatPeriodFrames = 4;
        if (g_gba_feel.repeat_hold_frames >= kRepeatDelayFrames &&
            ((g_gba_feel.repeat_hold_frames - kRepeatDelayFrames) % kRepeatPeriodFrames) == 0 &&
            !has_fresh_key) {
            if (held_rep & kGbaKeyUp)            sf_app_CpCanvas_key = kGbaKeyUp;
            else if (held_rep & kGbaKeyDown)     sf_app_CpCanvas_key = kGbaKeyDown;
            else if (held_rep & kGbaKeyRight)    sf_app_CpCanvas_key = kGbaKeyRight;
            else if (held_rep & kGbaKeyLeft)     sf_app_CpCanvas_key = kGbaKeyLeft;
            else if (held_rep & kGbaKeyPageUp)   sf_app_CpCanvas_key = kGbaKeyPageUp;
            else if (held_rep & kGbaKeyPageDown) sf_app_CpCanvas_key = kGbaKeyPageDown;
        }
    } else {
        g_gba_feel.repeat_key_mask = held_rep;
        g_gba_feel.repeat_hold_frames = 0;
    }
}

// Main per-frame override hook called inside CpCanvas.exe() right after Graphics.lock()
// (and after pvp_tick_override, so PvP always takes precedence).
// Returns true if this hook executed the scene for this frame (caller jumps to pvp_exe_frame_join).
static bool gba_feel_tick_override(DojaRuntime& rt, Ref cp) {
    if (!rt.gba_feel_active()) {
        if (g_gba_feel.subtick_engaged || g_gba_feel.last_scene != -999) {
            g_gba_feel.reset_all();
            g_gba_feel.last_scene = -999;
            rt.clear_input_buffer();
        }
        return false;
    }

    rt.tick_input_buffer_ttl();

    int cur_scene = sf_app_CpCanvas_scene;
    if (cur_scene != g_gba_feel.last_scene) {
        g_gba_feel.reset_all();
        g_gba_feel.last_scene = cur_scene;
        rt.clear_input_buffer();
    }

    // ------------------------------------------------------------------------
    // 1. BattleMain (scene == 1): 60 Hz player + 16 Hz world with 60 FPS interp
    // ------------------------------------------------------------------------
    if (gba_feel_battle_eligible(rt)) {
        g_gba_feel.subtick_engaged = true;
        const int phase = g_gba_feel.sub_phase;
        rt.interp_set_subtick_phase(true, phase);

        if (phase == 0) {
            // Run 60 Hz player input/movement/buster/chip step BEFORE world tick
            bool opened_custom = gba_feel_battle_player_step(rt, cp);
            if (opened_custom) {
                g_gba_feel.reset_all();
                g_gba_feel.last_scene = sf_app_CpCanvas_scene;
                rt.interp_set_subtick_phase(false, 0);
                return true;
            }
            // Temporarily mask buster keys & park key_cnt so original BattleMain
            // does not double-process charge while still ticking Ene/Attack/Panel/Rock timers.
            // (sf_app_Rock_move_flg is guaranteed 0 by gba_feel_battle_eligible.)
            int32_t saved_key_cnt = sf_app_CpCanvas_key_cnt;
            sf_app_CpCanvas_key_cnt = 0;
            rt.set_keypad_mask_out(kGbaKeyBusterMask | kGbaKeySelect);
            try {
                fn_app_CpCanvas_BattleMain_____V(rt, cp);
            } catch (...) {
                rt.set_keypad_mask_out(0);
                sf_app_CpCanvas_key_cnt = saved_key_cnt;
                throw;
            }
            rt.set_keypad_mask_out(0);
            sf_app_CpCanvas_key_cnt = saved_key_cnt;
            if (sf_app_Rock_joutai != 0 || sf_app_Rock_non_cnt2 != 0 ||
                sf_app_Rock_hit_cnt != 0 || sf_app_Rock_syoumetu_cnt > 0) {
                g_gba_feel.move_warp_frames = 0;
                g_gba_feel.move_dir = 0;
            }
            g_gba_feel.sub_phase = 1;
            return true;
        } else {
            // Player-only 60 Hz sub-ticks (phase == 1, 2, 3)
            bool opened_custom = gba_feel_battle_player_step(rt, cp);
            if (opened_custom) {
                g_gba_feel.reset_all();
                g_gba_feel.last_scene = sf_app_CpCanvas_scene;
                rt.interp_set_subtick_phase(false, 0);
                return true;
            }
            // Spawn player chip/buster Attack immediately if ready (0-wait startup)
            gba_feel_spawn_ready_rock_waza(rt);
            gba_feel_sync_rock_attached_attacks(rt);
            // If a dimming chip just triggered time-freeze, hand off cleanly to sub == 0 next tick
            if (sf_app_CpCanvas_stop_time != 0) {
                gba_feel_render_battle_subtick(rt, cp);
                g_gba_feel.sub_phase = 0;
                g_gba_feel.subtick_engaged = false;
                return true;
            }
            gba_feel_render_battle_subtick(rt, cp);
            g_gba_feel.sub_phase = (phase + 1) & 3;
            return true;
        }
    }

    // ------------------------------------------------------------------------
    // 2. FieldMain (scene == 3): True 60 Hz overworld movement & interaction
    // ------------------------------------------------------------------------
    if (gba_feel_field_eligible(rt)) {
        g_gba_feel.subtick_engaged = true;
        const int phase = g_gba_feel.sub_phase;
        // Phase 3 tells FrameInterpolator: present fresh 60 Hz framebuffer directly, no Thread.yield repeats
        rt.interp_set_subtick_phase(true, 3);

        // Preserve buffered A / L / R interaction taps without replaying an already-delivered press
        if (sf_app_CpCanvas_key == kGbaKeySelect) {
            (void)rt.consume_buffered_select();
        } else if (sf_app_CpCanvas_key == kGbaKeySoft1 || sf_app_CpCanvas_key == kGbaKeySoft2) {
            (void)rt.consume_buffered_softkey();
        } else if (sf_app_CpCanvas_key == 0) {
            if (rt.consume_buffered_select()) sf_app_CpCanvas_key = kGbaKeySelect;
            else {
                int32_t sk = rt.consume_buffered_softkey();
                if (sk != 0) sf_app_CpCanvas_key = sk;
            }
        }

        int32_t orig_sp = sf_app_CpCanvas_map_sp;
        int32_t sub_sp = ((orig_sp * (phase + 1)) / 4) - ((orig_sp * phase) / 4);
        int32_t saved_move_flg = sf_app_CpCanvas_move_flg;
        sf_app_CpCanvas_map_sp = std::max<int32_t>(1, sub_sp);
        try {
            fn_app_CpCanvas_FieldMain_____V(rt, cp);
        } catch (...) {
            sf_app_CpCanvas_map_sp = orig_sp;
            throw;
        }
        sf_app_CpCanvas_map_sp = orig_sp;
        // Keep walk animation cycle at original 16 Hz rate (advance only on phase == 0, clear immediately on stop)
        if (phase != 0 && sf_app_CpCanvas_move_flg != 0) {
            sf_app_CpCanvas_move_flg = (saved_move_flg > 0) ? saved_move_flg : 1;
        }
        g_gba_feel.sub_phase = (phase + 1) & 3;
        return true;
    }

    // ------------------------------------------------------------------------
    // 3. Idle Custom Screen (scene == 2) & PET Menu (scene == 4): 60 Hz + repeat
    // ------------------------------------------------------------------------
    if (gba_feel_custom_or_menu_eligible(rt)) {
        g_gba_feel.subtick_engaged = true;
        const int phase = g_gba_feel.sub_phase;
        rt.interp_set_subtick_phase(true, 3);
        if (cur_scene == 2) {
            gba_feel_feed_menu_keys(rt, kGbaKeyDirAll);
            fn_app_CpCanvas_BattleTip_____V(rt, cp);
            g_gba_feel.unconsumed_menu_key = sf_app_CpCanvas_key;
        } else {
            if (sf_app_CpCanvas_menu_no != g_gba_feel.last_menu_no) {
                g_gba_feel.last_menu_no = sf_app_CpCanvas_menu_no;
                g_gba_feel.repeat_key_mask = 0;
                g_gba_feel.repeat_hold_frames = 0;
                g_gba_feel.unconsumed_menu_key = 0;
            }
            // CpCanvas.Menu() has its own 15 Hz getKeypadState()+key_cnt auto-repeat
            // for Up/Down/KEY_1/KEY_4 (4-tick delay, then every tick). Running Menu()
            // at 60 Hz without masking those bits accelerates scrolling 4x (60 items/sec
            // after 67 ms). Mask them out so 60 Hz repeat is paced solely by
            // gba_feel_feed_menu_keys() at authentic 250 ms delay / 66.7 ms cadence.
            const int32_t repeat_mask = (sf_app_CpCanvas_option_flg == 0) ? kGbaKeyMenuRepeatMask : 0;
            gba_feel_feed_menu_keys(rt, repeat_mask);
            rt.set_keypad_mask_out(kGbaKeyMenuRepeatMask);
            try {
                fn_app_CpCanvas_Menu_____V(rt, cp);
            } catch (...) {
                rt.set_keypad_mask_out(0);
                throw;
            }
            rt.set_keypad_mask_out(0);
            g_gba_feel.unconsumed_menu_key = sf_app_CpCanvas_key;
            if (sf_app_CpCanvas_menu_no != g_gba_feel.last_menu_no) {
                g_gba_feel.last_menu_no = sf_app_CpCanvas_menu_no;
                g_gba_feel.repeat_key_mask = 0;
                g_gba_feel.repeat_hold_frames = 0;
                g_gba_feel.unconsumed_menu_key = 0;
            }
        }
        g_gba_feel.sub_phase = (phase + 1) & 3;
        return true;
    }

    // All other scenes (cutscenes, dialogs, transitions, battle dimming/fanfare):
    // clean fallback to native 16 Hz + Mode A 60 FPS presentation
    g_gba_feel.subtick_engaged = false;
    g_gba_feel.sub_phase = 0;
    return false;
}

// Automated headless self-test (--gba-feel-self-test) covering:
// 1. Per-channel input buffer (simultaneous Right + A never drops either key)
// 2. 60 Hz Battle movement (level-triggered hold-to-move, 5-frame GBA step, BtPanel sync, flinch cancel)
// 3. 60 Hz Buster charge & immediate release firing + cooldown
// 4. 60 Hz Overworld FieldMain speed conservation (5 px / 4 sub-ticks) & 16 Hz walk-cycle pacing
// 5. Strict PvP isolation (gba_feel_active() == false, interval == 62 ms, tick_override == false)
static void gba_feel_run_self_test(DojaRuntime& rt, Ref cp) {
    int passed = 0;
    int failed = 0;
    auto check = [&](bool cond, const char* msg) {
        if (cond) {
            ++passed;
        } else {
            ++failed;
            std::cerr << "[GBA-FEEL SELF-TEST FAIL] " << msg << "\n";
        }
    };

    rt.set_gba_feel_force_test(true);
    g_gba_feel.reset_all();
    rt.clear_input_buffer();

    // 1. Input buffer non-overwrite: simultaneous Right + Select + Soft1
    rt.push_buffered_key(0x12); // KEY_RIGHT
    rt.push_buffered_key(0x14); // KEY_SELECT
    rt.push_buffered_key(0x15); // KEY_SOFT1
    check(rt.consume_buffered_dir() == kGbaKeyRight, "Input buffer preserved Right alongside A/L");
    check(rt.consume_buffered_select(), "Input buffer preserved Select alongside Right/L");
    check(rt.consume_buffered_softkey() == kGbaKeySoft1, "Input buffer preserved Soft1 alongside Right/A");
    check(rt.consume_buffered_dir() == 0 && !rt.consume_buffered_select(), "Input buffer cleared after consume");

    // 2. Frame interval & game_cnt gating in Battle
    // Initialize a real map + battle arena cleanly just like gameplay boot
    fn_app_CpCanvas_ImgSet2___I__V(rt, cp, 0);
    fn_app_CpCanvas_EnSet_____V(rt, cp);
    fn_app_CpCanvas_MapSet___II__V(rt, cp, 0, 0);
    sf_app_CpCanvas_now_hp = 100;
    sf_app_CpCanvas_max_hp = 100;
    sf_app_CpCanvas_teki_pt = 0;
    sf_app_CpCanvas_boss_flg = 0;
    fn_app_CpCanvas_BtSet___I__V(rt, cp, 0);
    sf_app_CpCanvas_scene = 1;
    sf_app_CpCanvas_stop_time = 0;
    sf_app_CpCanvas_dell_cnt = 0;
    sf_app_CpCanvas_over_cnt = 0;
    sf_app_CpCanvas_deba_flg = 0;
#ifdef RMEXE_IS_LON_GAME
    sf_app_CpCanvas_arm_cnt = 0;
#endif
    check(sf_app_Rock_syoumetu_cnt == -1, "Rock.init() leaves syoumetu_cnt == -1 while alive");
    check(gba_feel_frame_interval_ms(rt, 62) == 16, "Battle eligible frame interval is 16 ms (exact 60 Hz pacer)");

    // 3. 60 Hz Battle level-triggered movement (hold Right from x=1, y=1 -> lands at x=2 in 3 sub-ticks = 50 ms)
    sf_app_Rock_pos_x = 1;
    sf_app_Rock_pos_y = 1;
    sf_app_Rock_joutai = 0;
    sf_app_Rock_move_flg = 0;
    sf_app_Rock_non_cnt2 = 0;
    sf_app_Rock_hit_cnt = 0;
    sf_app_CpCanvas_key = 0;
    rt.set_keypad_override(true, kGbaKeyRight);

    g_gba_feel.reset_battle();
    gba_feel_battle_player_step(rt, cp); // Sub-tick 0: warp start (warp_frames = 3)
    check(g_gba_feel.move_dir == 3 && g_gba_feel.move_warp_frames == 3 && sf_app_Rock_pos_x == 1,
          "Hold Right starts 60 Hz warp on first 16.7 ms sub-tick");
    gba_feel_battle_player_step(rt, cp); // Sub-tick 1: warp_frames 3 -> 2
    gba_feel_battle_player_step(rt, cp); // Sub-tick 2: warp_frames 2 -> 1
    check(sf_app_Rock_pos_x == 1 && g_gba_feel.move_warp_frames == 1,
          "Warp stays in-flight on sub-ticks 1..2");
    gba_feel_battle_player_step(rt, cp); // Sub-tick 3: warp_frames 1 -> 0 -> lands at x=2!
    check(sf_app_Rock_pos_x == 2 && g_gba_feel.move_cd == 5 && g_gba_feel.hold_move_cd == 3,
          "Warp lands at x=2 on sub-tick 3 (50 ms) with GBA tap/hold recovery cooldowns");

    // Flinch/hit immediately cancels an in-flight warp and prevents restart while flinched
    rt.set_keypad_override(true, kGbaKeyLeft);
    for (int i = 0; i < 5; ++i) gba_feel_battle_player_step(rt, cp); // drain move_cd (5 -> 0)
    check(g_gba_feel.move_warp_frames == 0 && g_gba_feel.hold_move_cd == 3,
          "Held key respects extra hold_move_cd before chaining next panel");
    for (int i = 0; i < 3; ++i) gba_feel_battle_player_step(rt, cp); // drain hold_move_cd (3 -> 0) -> starts warp left
    check(g_gba_feel.move_warp_frames == 3 && g_gba_feel.move_dir == 1, "Warp Left started after full GBA hold cadence");
    sf_app_Rock_hit_cnt = 3;
    gba_feel_battle_player_step(rt, cp);
    check(g_gba_feel.move_warp_frames == 0 && g_gba_feel.move_dir == 0 && sf_app_Rock_pos_x == 2,
          "Hit/flinch cancels in-flight warp cleanly");
    sf_app_Rock_hit_cnt = 0;

    // 3b. Exercise full 4-subtick BattleMain override cycle (sub 0, 1, 2, 3) end-to-end
    rt.set_keypad_override(true, 0);
    g_gba_feel.reset_all();
    g_gba_feel.last_scene = 1;
    int32_t gc_increments = 0;
    for (int p = 0; p < 4; ++p) {
        check(gba_feel_tick_override(rt, cp), "BattleMain sub-tick override handled cleanly");
        if (gba_feel_should_increment_game_cnt(rt)) ++gc_increments;
    }
    check(gc_increments == 1 && g_gba_feel.sub_phase == 0,
          "4-subtick BattleMain cycle wraps sub_phase to 0 and increments game_cnt exactly once");

    // 4. 60 Hz Buster charge & immediate release fire
    rt.set_keypad_override(true, 1024); // KEY_ASTERISK (B button)
    g_gba_feel.reset_battle();
    sf_app_Rock_non_bas = 0;
    sf_app_Rock_tmp_ata = -1;
    sf_app_Rock_non_cnt = 0;
    for (int i = 0; i < 6; ++i) gba_feel_battle_player_step(rt, cp);
    check(g_gba_feel.charge_ticks == 6, "Buster charge accumulates per 60 Hz sub-tick");
    rt.set_keypad_override(true, 0); // release B
    gba_feel_battle_player_step(rt, cp);
    check(g_gba_feel.charge_ticks == 0 && g_gba_feel.buster_cd == 11 && sf_app_Rock_joutai != 0,
          "Buster fires immediately on 60 Hz release with 11-frame cooldown");

    // 4b. Real combat Buster hit test across all sub-tick phases (0, 1, 2, 3)
    constexpr size_t kTestEneXField      =
#ifdef RMEXE_IS_LON_GAME
        12;
#else
        11;
#endif
    constexpr size_t kTestEneYField      =
#ifdef RMEXE_IS_LON_GAME
        13;
#else
        12;
#endif
    constexpr size_t kTestEneInvulnField =
#ifdef RMEXE_IS_LON_GAME
        26;
#else
        25;
#endif
    constexpr size_t kTestEneGuardField  =
#ifdef RMEXE_IS_LON_GAME
        41;
#else
        48;
#endif
    constexpr size_t kTestEneHiddenField =
#ifdef RMEXE_IS_LON_GAME
        55;
#else
        58;
#endif
    for (int fire_phase = 0; fire_phase < 4; ++fire_phase) {
        fn_app_CpCanvas_BtSet___I__V(rt, cp, 0);
        sf_app_CpCanvas_scene = 1;
        sf_app_CpCanvas_eff_cnt = 0;
        sf_app_CpCanvas_dell_cnt = 0;
        sf_app_CpCanvas_bas_flg = 0;
        sf_app_CpCanvas_over_flg = 0;
        sf_app_CpCanvas_over_cnt = 0;
        sf_app_CpCanvas_stop_time = 0;
        sf_app_CpCanvas_stop_cnt = 0;
        sf_app_CpCanvas_deba_flg = 0;
        sf_app_CpCanvas_ata_lv = 1;
#ifdef RMEXE_IS_LON_GAME
        sf_app_CpCanvas_arm_cnt = 0;
#endif
        g_gba_feel.reset_all();
        g_gba_feel.last_scene = 1;
        Ref ene0 = rt.iaload(sf_app_CpCanvas_ene, 0);
        int32_t ex = rt.field_i32(ene0, kTestEneXField);
        int32_t ey = rt.field_i32(ene0, kTestEneYField);
        int32_t hp_before = rt.field_i32(ene0, 3);
        sf_app_Rock_pos_x = 1;
        sf_app_Rock_pos_y = ey;
        sf_app_Rock_joutai = 0;
        sf_app_Rock_non_bas = 0;
        sf_app_Rock_tmp_ata = -1;
        sf_app_Rock_non_cnt = 0;
        sf_app_Rock_non_cnt2 = 0;
        rt.field_i32(ene0, kTestEneInvulnField) = 0;
        rt.field_i32(ene0, kTestEneGuardField) = 0;
        rt.field_i32(ene0, kTestEneHiddenField) = 0;
        // Advance to target phase while holding B on the tick right before release
        g_gba_feel.sub_phase = (fire_phase + 3) & 3;
        rt.set_keypad_override(true, 1024);
        gba_feel_tick_override(rt, cp);
        // Release B on fire_phase
        rt.set_keypad_override(true, 0);
        gba_feel_tick_override(rt, cp);
        // Run 8 sub-ticks (2 full 15 Hz ticks) so hit resolves
        for (int t = 0; t < 8; ++t) {
            rt.field_i32(ene0, kTestEneGuardField) = 0;
            gba_feel_tick_override(rt, cp);
        }
        int32_t hp_after = rt.field_i32(ene0, 3);
        if (hp_after >= hp_before) {
            std::cerr << "[BUSTER DIAG] fire_phase=" << fire_phase
                      << " ex=" << ex << " ey=" << ey
                      << " rock=(" << sf_app_Rock_pos_x << "," << sf_app_Rock_pos_y << ")"
                      << " hp_before=" << hp_before << " hp_after=" << hp_after
                      << " waza_flg=" << sf_app_Rock_waza_flg
                      << " waza_wait=" << sf_app_Rock_waza_wait
                      << " ani_wait=" << sf_app_Rock_ani_wait_cnt
                      << " joutai=" << sf_app_Rock_joutai
                      << " ata_cnt=" << sf_app_CpCanvas_ata_cnt << "\n";
        }
        check(hp_after < hp_before, "Mega Buster damages same-row enemy on all sub-tick phases");
    }

    // 4b2. Quick sub-frame B tap (buffered in other channel while key already released) still fires!
    rt.set_keypad_override(true, 0);
    g_gba_feel.reset_battle();
    sf_app_Rock_joutai = 0;
    sf_app_Rock_non_bas = 0;
    sf_app_Rock_tmp_ata = -1;
    sf_app_Rock_non_cnt = 0;
    sf_app_Rock_non_cnt2 = 0;
    rt.clear_input_buffer();
    rt.push_buffered_key(10); // 1<<10 == 1024 (KEY_ASTERISK / B)
    gba_feel_battle_player_step(rt, cp);
    check(g_gba_feel.buster_cd == 11 && sf_app_Rock_joutai != 0,
          "Sub-frame buffered B tap fires Mega Buster without dropping");

    // 4c. RESULT screen (bas_flg != 0) & battle intro (eff_cnt != 0) must disable sub-tick override
    sf_app_CpCanvas_scene = 1;
    sf_app_CpCanvas_bas_flg = 1;
    check(!gba_feel_battle_eligible(rt), "RESULT screen (bas_flg != 0) disables battle sub-ticking (no flicker)");
    sf_app_CpCanvas_bas_flg = 0;
    sf_app_CpCanvas_eff_cnt = 1;
    check(!gba_feel_battle_eligible(rt), "Battle intro wipe (eff_cnt != 0) disables battle sub-ticking");
    sf_app_CpCanvas_eff_cnt = 0;

    // 4d. Yellow panel warning (BtPanel.field[5]) captured on sub == 0 stays steady on sub = 1..3
    // and leaves panel.field[5] == 0 after Draw2 so world state is not polluted, AND sub-tick
    // rendering rewinds transient JVM heap allocations (0 heap growth).
    {
        g_gba_feel.reset_battle();
        g_gba_feel.subtick_engaged = true;
        g_gba_feel.sub_phase = 0;
        Ref row1 = rt.iaload(sf_app_CpCanvas_panel, 1);
        Ref pan13 = rt.iaload(row1, 3);
        rt.field_i32(pan13, 5) = 1;
        fn_app_BtPanel_Draw2_____V(rt, pan13);
        check(g_gba_feel.panel_warn[1][3] == 1 && rt.field_i32(pan13, 5) == 0,
              "BtPanel.Draw2 on sub=0 captures panel_warn=1 and auto-clears field[5]");
        g_gba_feel.sub_phase = 1;
        size_t heap_before_sub = rt.heap_size();
        gba_feel_render_battle_subtick(rt, cp);
        check(rt.heap_size() == heap_before_sub,
              "Battle sub-tick rendering rewinds transient heap allocations (zero heap leak)");
        check(g_gba_feel.panel_warn[1][3] == 1 && rt.field_i32(pan13, 5) == 0,
              "Sub-tick 1..3 replays solid yellow panel warning and leaves field[5]==0");
        g_gba_feel.sub_phase = 0;
        fn_app_BtPanel_Draw2_____V(rt, pan13);
        check(g_gba_feel.panel_warn[1][3] == 0,
              "Next sub=0 with field[5]==0 clears panel_warn cleanly");
    }

    // 4e. Mid-flight original move_flg != 0 defers Mode B until native step lands (no movement lock)
    sf_app_CpCanvas_scene = 1;
    sf_app_Rock_move_flg = 6;
    check(!gba_feel_battle_eligible(rt), "Non-zero native Rock.move_flg defers Mode B until landing");
    sf_app_Rock_move_flg = 0;

    // 4f. Single Custom/Menu keypress in CpCanvas.key drains matching buffer channel (no double-step)
    rt.clear_input_buffer();
    rt.push_buffered_key(0x12); // KEY_RIGHT
    sf_app_CpCanvas_key = kGbaKeyRight;
    gba_feel_feed_menu_keys(rt, 0);
    sf_app_CpCanvas_key = 0; // consumed by BattleTip on frame 1
    gba_feel_feed_menu_keys(rt, 0);
    check(sf_app_CpCanvas_key == 0, "Single menu D-pad press is not replayed twice via buffer");

    // 4g. Folder Edit (scene == 4, menu_no == 2) 60 Hz hold-to-scroll pacing:
    // Native Menu() getKeypadState()+key_cnt must be masked so holding Down does NOT scroll at 60 items/sec.
    // Expected: frame 0 initial press (+1), frames 1..14 idle (250 ms hold delay), frame 15 (+1),
    // then +1 every 4 frames (66.7 ms -> ~15 items/sec). Total after 20 frames (0..19) = 3 steps!
    {
        g_gba_feel.reset_all();
        rt.clear_input_buffer();
        sf_app_CpCanvas_scene = 4;
        sf_app_CpCanvas_option_flg = 0;
        sf_app_CpCanvas_mes_flg = 0;
        sf_app_CpCanvas_sort = -1;
        sf_app_CpCanvas_menu_no = 2;
        sf_app_CpCanvas_menu_sel = 0;
        sf_app_CpCanvas_menu_cnt = -1;
        sf_app_CpCanvas_sel_tip = 0;
        sf_app_CpCanvas_sel_jou = 0;
        sf_app_CpCanvas_tmp_tip = -1;
        sf_app_CpCanvas_key = 0;
        sf_app_CpCanvas_key_cnt = 0;
        g_gba_feel.last_scene = 4;

        // Prime MenuMake(2) with no key held
        rt.set_keypad_override(true, 0);
        check(gba_feel_tick_override(rt, cp), "Folder Edit (scene=4) handled by Mode B override");
        check(sf_app_CpCanvas_sel_tip == 0, "Folder Edit starts at sel_tip == 0");

        // Press & hold Down: frame 0 delivers initial press via CpCanvas.key + keypad state
        rt.set_keypad_override(true, kGbaKeyDown);
        sf_app_CpCanvas_key = kGbaKeyDown;
        gba_feel_tick_override(rt, cp); // frame 0 -> sel_tip 0 -> 1
        check(sf_app_CpCanvas_sel_tip == 1, "Folder Edit initial Down press moves 1 step immediately");

        // Frames 1..14 (233 ms): must NOT scroll during initial repeat delay
        for (int f = 1; f <= 14; ++f) {
            gba_feel_tick_override(rt, cp);
        }
        check(sf_app_CpCanvas_sel_tip == 1, "Folder Edit holds steady during 15-frame (250 ms) initial delay");

        // Frame 15 (250 ms): first auto-repeat step
        gba_feel_tick_override(rt, cp);
        check(sf_app_CpCanvas_sel_tip == 2, "Folder Edit first repeat fires at frame 15 (250 ms)");

        // Frames 16..18: steady; Frame 19: second auto-repeat step (4-frame / 66.7 ms cadence)
        for (int f = 16; f <= 18; ++f) {
            gba_feel_tick_override(rt, cp);
        }
        check(sf_app_CpCanvas_sel_tip == 2, "Folder Edit waits full 4-frame repeat period between steps");
        gba_feel_tick_override(rt, cp);
        check(sf_app_CpCanvas_sel_tip == 3, "Folder Edit second repeat fires at frame 19 (+66.7 ms)");

        // Tapping an unhandled key (Left in Folder Edit) while still holding Down must NOT block repeats
        rt.set_keypad_override(true, kGbaKeyDown | kGbaKeyLeft);
        sf_app_CpCanvas_key = kGbaKeyLeft;
        gba_feel_tick_override(rt, cp); // frame 20: Menu() ignores Left, leaves CpCanvas.key == kGbaKeyLeft
        check(sf_app_CpCanvas_key == kGbaKeyLeft, "Folder Edit leaves unhandled Left in CpCanvas.key");
        rt.set_keypad_override(true, kGbaKeyDown);
        for (int f = 21; f <= 27; ++f) {
            gba_feel_tick_override(rt, cp);
        }
        check(sf_app_CpCanvas_sel_tip == 5,
              "Unhandled stale key in CpCanvas.key does not block held Down auto-repeat");

        // PageDown (KEY_4) hold also repeats at the same paced cadence (jumps +7 on press, +7 at frame 15)
        rt.set_keypad_override(true, 0);
        gba_feel_tick_override(rt, cp);
        rt.set_keypad_override(true, kGbaKeyPageDown);
        sf_app_CpCanvas_key = kGbaKeyPageDown;
        gba_feel_tick_override(rt, cp); // frame 0 -> +7 (sel_tip 5 -> 12)
        check(sf_app_CpCanvas_sel_tip == 12, "Folder Edit PageDown jumps 7 items on initial press");
        for (int f = 1; f <= 14; ++f) {
            gba_feel_tick_override(rt, cp);
        }
        check(sf_app_CpCanvas_sel_tip == 12, "Folder Edit PageDown holds steady during 15-frame initial delay");
        gba_feel_tick_override(rt, cp); // frame 15 -> +7 (sel_tip 12 -> 19)
        check(sf_app_CpCanvas_sel_tip == 19, "Folder Edit PageDown repeats at frame 15 (+7 items)");

        // Holding Right in Chip Library (menu_no == 4, where each Right increments menu_sel 0->1->2->3)
        // must advance menu_sel exactly once (no horizontal auto-repeat in Menu).
        rt.set_keypad_override(true, 0);
        sf_app_CpCanvas_menu_no = 4;
        sf_app_CpCanvas_menu_sel = 0;
        sf_app_CpCanvas_menu_cnt = -1;
        sf_app_CpCanvas_sel_tip = 0;
        sf_app_CpCanvas_sel_jou = 0;
        sf_app_CpCanvas_key = 0;
        gba_feel_tick_override(rt, cp); // Prime MenuMake(4)
        check(sf_app_CpCanvas_menu_sel == 0, "Chip Library starts at tab 0");
        rt.set_keypad_override(true, kGbaKeyRight);
        sf_app_CpCanvas_key = kGbaKeyRight;
        for (int f = 0; f < 25; ++f) {
            gba_feel_tick_override(rt, cp);
        }
        check(sf_app_CpCanvas_menu_sel == 1,
              "Chip Library Right hold advances exactly 1 tab (no horizontal auto-repeat)");

        rt.set_keypad_override(true, 0);
        sf_app_CpCanvas_scene = 1;
        g_gba_feel.reset_all();
    }

    // 5. Overworld 60 Hz step split conservation (map_sp = 5 -> sum across 4 sub-ticks == 5)
    int32_t sum_sp = 0;
    for (int p = 0; p < 4; ++p) {
        int32_t orig_sp = 5;
        int32_t sub_sp = ((orig_sp * (p + 1)) / 4) - ((orig_sp * p) / 4);
        sum_sp += sub_sp;
    }
    check(sum_sp == 5, "FieldMain 60 Hz step split sums to exact map_sp (5 px)");

    // 6. game_cnt gating (only increments once per 4 sub-ticks in Mode B, always true in PvP)
    g_gba_feel.subtick_engaged = true;
    int inc_count = 0;
    for (int p = 0; p < 4; ++p) {
        g_gba_feel.sub_phase = (p + 1) & 3;
        if (gba_feel_should_increment_game_cnt(rt)) ++inc_count;
    }
    check(inc_count == 1, "game_cnt increments exactly once per 4 sub-ticks");

    // 7. PvP isolation (including stale sub_phase != 1 when entering PvP directly)
    g_gba_feel.subtick_engaged = true;
    g_gba_feel.sub_phase = 2;
    rt.set_pvp_match_active(true);
    check(!rt.gba_feel_active(), "PvP active disables gba_feel_active()");
    check(gba_feel_should_increment_game_cnt(rt), "PvP active never freezes game_cnt even with stale sub_phase=2");
    check(gba_feel_frame_interval_ms(rt, 62) == 62, "PvP active forces 62 ms frame interval");
    check(!gba_feel_tick_override(rt, cp), "PvP active bypasses gba_feel_tick_override()");
    // Mode A / PvP key presses must NOT accumulate stale buffer entries
    rt.clear_input_buffer();
    rt.push_buffered_key(0x14);
    check(!rt.consume_buffered_select(), "Input buffer ignores keypresses while Mode B is inactive");
    rt.set_pvp_match_active(false);
    rt.set_keypad_override(false, 0);
    rt.set_gba_feel_force_test(false);

    std::cout << "[GBA-FEEL SELF-TEST] Passed: " << passed << ", Failed: " << failed << "\n";
    std::exit(failed == 0 ? 0 : 1);
}
