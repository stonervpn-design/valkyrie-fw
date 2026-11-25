#include "protocol_items.h"

const SubGhzProtocol* const subghz_protocol_registry_items[] = {

    &subghz_protocol_princeton,

    &subghz_protocol_raw,

    &subghz_protocol_bin_raw,

    // Generic KeeLoq decoder (v2.0.12): some cars use KeeLoq rolling-code fobs,
    // so register it here too (keys live in this app's keeloq_mfcodes) so a
    // KeeLoq signal decodes whichever app the user opens. This activates the
    // internal app's existing KeeLoq key/decrypt/BF2 UI. Decoders run in
    // parallel, so a KeeLoq-based automotive signal may additionally raise a
    // "KeeLoq" entry alongside its specific decode (e.g. KIA) - additive, never
    // a replacement. Confirm history behaviour on hardware.
    &subghz_protocol_keeloq,

    &subghz_protocol_vag,
    &subghz_protocol_porsche_cayenne,
    &subghz_protocol_ford_v0,
    &subghz_protocol_fiat_spa,

    &subghz_protocol_subaru,
    &subghz_protocol_mazda_siemens,
    &subghz_protocol_kia_v0,
    &subghz_protocol_kia_v1,
    &subghz_protocol_kia_v2,
    &subghz_protocol_kia_v3_v4,
    &subghz_protocol_kia_v5,
    &subghz_protocol_kia_v6,
    &subghz_protocol_suzuki,
    &subghz_protocol_mitsubishi_v0,
    &subghz_protocol_mitsubishi_v0a,
    &subghz_protocol_star_line,
    &subghz_protocol_scher_khan,
    &subghz_protocol_sheriff_cfm,
    &subghz_protocol_chrysler,
    &subghz_protocol_kia_v7,
    &subghz_protocol_mazda_v0,
    // --- 2026-11-25: decode-only (no encoder = replay-only) protocols REMOVED
    //     per user request to shed replay-only decoders. Previously here:
    //     ducato_v0, jeep_v0, renault_v2/v3/v4, audi_v2/v3, nissan_v0, vag_polo,
    //     chevrolet_v0, mazda_v1 (+ gm_v0/ldv_v0 already dropped 2026-11-17).
    //     .c files kept in-tree (linker-GC'd); re-register to restore.
    &subghz_protocol_mazda_v2,
    &subghz_protocol_datsun_lada,
    &subghz_protocol_mercedes_v1,
    &subghz_protocol_bmw,
    // 2026-11-25 REMOVED decode-only: bmw_v2, bmw_v3, lexus_v0, mitsubishi_v1,
    //   mitsubishi_v2, keyfob1, honda_v4..v10 (replay-only, no encoder).
    &subghz_protocol_honda_v0,
    &honda_static_protocol,
    &honda_v1_protocol,
    &ford_protocol_v1,
    &ford_protocol_v2,
    &ford_protocol_v3,
    &fiat_protocol_v0,
    &fiat_v1_protocol,
    &fiat_v2_protocol,
    &renault_v0_protocol,
    &subghz_protocol_renault_v1,
    &subghz_protocol_gm,
    &subghz_protocol_toyota,
    // 2026-11-25 REMOVED decode-only: toyota_pwm (replay-only, no encoder).
    &subghz_protocol_psa,

    // === Valkyrie2.0 v2.1 2026-10-21: formerly-externalized autos brought LIVE ===
    // Were subghz_ext_auto_g1/g2/g3 .fal; groups DISABLED in application.fam.
    // --- was group g1 ---
    &subghz_protocol_fiat_v2_v3_v5,
    &subghz_protocol_toyota_v0,
    &subghz_protocol_honda_v2_v3,
    &hyundai_kia_rio_protocol,
    &santa_fe_protocol,
    &subghz_protocol_peugot_v0,
    &subghz_protocol_audi_v1,
    // --- was group g2 ---
    // 2026-11-25 REMOVED non-functional encoder stubs (can't TX = replay-only):
    //   gm_rke, opel_v0, continental_rke, siemens_vdo.
    &subghz_protocol_tesla_charge,
    // --- was group g3 ---
    // hitag2 KEPT: encoder is a stub, but its DECODER feeds the offline Hitag2
    // GPU cracker (capture -> crack key -> forge). Decode/ID value, not replay-only.
    &subghz_protocol_hitag2,
    &porsche_touareg_protocol,
    &subghz_protocol_astrostart,
    &subghz_protocol_audiovox,
    &subghz_protocol_compustar,

    // === Valkyrie2.0 v2.1 2026-10-21: SubRATT-only protocols promoted LIVE into main ===
    // Gates/garages/classics that previously lived only in the SubRATT attack fap.
    &subghz_protocol_came,
    &subghz_protocol_nice_flo,
    &subghz_protocol_chamb_code,
    &subghz_protocol_linear,
    &subghz_protocol_ansonic,
    &subghz_protocol_smc5326,
    &subghz_protocol_holtek_th12x,
    &subghz_protocol_gate_tx,
    &subghz_protocol_marantec24,
    &subghz_protocol_legrand,
    &subghz_protocol_clemsa,
    &subghz_protocol_bett,
    &subghz_protocol_megacode,
    &subghz_protocol_doitrand,
    &subghz_protocol_feron,
    &subghz_protocol_gangqi,
    &subghz_protocol_hollarm,
    &subghz_protocol_honeywell,
    &subghz_protocol_intertechno_v3,
    &subghz_protocol_magellan,
    &subghz_protocol_mastercode,
    &subghz_protocol_allstar_firefly,
    &subghz_protocol_elplast,
    &subghz_protocol_linear_delta3,

    // === Valkyrie2.0 v2.1 2026-10-22: remaining in-tree protocols brought LIVE ===
    // Gates/garages/blinds/autos that were compiled but never registered.
    &subghz_protocol_alutech_at_4n,
    &subghz_protocol_audi,
    &subghz_protocol_beninca_arc,
    &subghz_protocol_came_atomo,
    &subghz_protocol_came_twee,
    &subghz_protocol_dickert_mahs,
    &subghz_protocol_ditec_gol4,
    &subghz_protocol_dooya,
    &subghz_protocol_faac_slh,
    &subghz_protocol_fiat_marelli,
    &subghz_protocol_hay21,
    &subghz_protocol_holtek,
    &subghz_protocol_honeywell_wdb,
    &subghz_protocol_hormann,
    &subghz_protocol_hundai,
    &subghz_protocol_ido,
    &subghz_protocol_jarolift,
    &subghz_protocol_keyfinder,
    &subghz_protocol_kinggates_stylo_4k,
    &subghz_protocol_land_rover_v0,
    &subghz_protocol_marantec,
    &subghz_protocol_mazda_infinity,
    &subghz_protocol_mercedes,
    &subghz_protocol_mic6sc2,
    &subghz_protocol_nero_radio,
    &subghz_protocol_nero_sketch,
    &subghz_protocol_nice_flor_s,
    &subghz_protocol_nord_ice,
    &subghz_protocol_phoenix_v2,
    &subghz_protocol_power_smart,
    &subghz_protocol_psa2,
    &subghz_protocol_revers_rb2,
    &subghz_protocol_roger,
    &subghz_protocol_secplus_v1,
    &subghz_protocol_secplus_v2,
    &subghz_protocol_somfy_keytis,
    &subghz_protocol_somfy_telis,
    &subghz_protocol_telcoma_edge,
    &subghz_protocol_treadmill37,

    // === Valkyrie2.0 v2.1 2026-10-22: ported from doctor-firmware ===
    &subghz_protocol_urmet,
    &subghz_protocol_keyfinder2,
    &subghz_protocol_doorbell32,
    &subghz_protocol_opel_v1,

    &subghz_protocol_bmw_cas3,
    // 2026-11-25 KAT port (Group B): gate remotes
    &subghz_protocol_freezer,
    &subghz_protocol_cardin_s508,
    &subghz_protocol_prastel,
    &subghz_protocol_hormann_bisecur,

};

const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = subghz_protocol_registry_items,
    .size = COUNT_OF(subghz_protocol_registry_items)};
