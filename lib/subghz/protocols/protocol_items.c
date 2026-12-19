#include "protocol_items.h"

/* === Valkyrie build variants (2026-11-25) ===
 * Two single-domain firmware images share this one registry via a build define
 * emitted from VALKYRIE_VARIANT (see site_scons/commandline.scons + firmware.scons):
 *   fbt ... VALKYRIE_VARIANT=auto   -> VALKYRIE_VARIANT_auto   (cars only)
 *   fbt ... VALKYRIE_VARIANT=gates  -> VALKYRIE_VARIANT_gates  (gates/garage/etc only)
 *   fbt ...                         -> VALKYRIE_VARIANT_full   (default: everything)
 * Unregistered protocols are linker-GC'd, so each single-domain image is much smaller
 * (frees flash for a fuller BLE stack). The .c files stay in-tree; nothing is deleted. */
#if !defined(VALKYRIE_VARIANT_auto) && !defined(VALKYRIE_VARIANT_gates) && \
    !defined(VALKYRIE_VARIANT_full)
#define VALKYRIE_VARIANT_full
#endif
#if defined(VALKYRIE_VARIANT_full) || defined(VALKYRIE_VARIANT_auto)
#define VALKYRIE_INCLUDE_AUTO
#endif
#if defined(VALKYRIE_VARIANT_full) || defined(VALKYRIE_VARIANT_gates)
#define VALKYRIE_INCLUDE_GATES
#endif

const SubGhzProtocol* const subghz_protocol_registry_items[] = {

    // === SHARED (both variants): base RF tools + KeeLoq (car alarms AND gates) ===
    &subghz_protocol_princeton,
    &subghz_protocol_raw,
    &subghz_protocol_bin_raw,
    &subghz_protocol_keeloq,

#ifdef VALKYRIE_INCLUDE_AUTO
    // === AUTOMOTIVE: car fobs + car alarms (valkyrie-auto / full) ===
    &subghz_protocol_vag,
    &subghz_protocol_porsche_cayenne,
    &subghz_protocol_ford_v0,
    &subghz_protocol_fiat_spa,
    &subghz_protocol_subaru,
    &subghz_protocol_mazda_siemens,
    &subghz_protocol_siemens_vdo,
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
    &subghz_protocol_mazda_v2,
    &subghz_protocol_datsun_lada,
    &subghz_protocol_mercedes_v1,
    &subghz_protocol_bmw,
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
    &subghz_protocol_psa,
    &subghz_protocol_fiat_v2_v3_v5,
    &subghz_protocol_toyota_v0,
    &subghz_protocol_honda_v2_v3,
    &hyundai_kia_rio_protocol,
    &santa_fe_protocol,
    &subghz_protocol_peugot_v0,
    &subghz_protocol_audi_v1,
    &subghz_protocol_tesla_charge,
    &subghz_protocol_hitag2,
    &porsche_touareg_protocol,
    &subghz_protocol_astrostart,
    &subghz_protocol_audiovox,
    &subghz_protocol_compustar,
    &subghz_protocol_audi,
    &subghz_protocol_fiat_marelli,
    &subghz_protocol_hundai,
    &subghz_protocol_land_rover_v0,
    &subghz_protocol_land_rover_rke,
    &subghz_protocol_vw_1,
    &subghz_protocol_subaru_v1,
    &subghz_protocol_belkorn,
    &subghz_protocol_opel_rolling,
    &subghz_protocol_opel_mokka,
    // 2026-12-15 KAT 2nd-wave (decoder+encoder): vehicle
    &subghz_protocol_isuzu_static,
    &subghz_protocol_renault_one_button,
    &subghz_protocol_jlr_v2,
    &subghz_protocol_microchip_hcs361,
    &subghz_protocol_microchip_hcs362,
    &subghz_protocol_mazda_infinity,
    &subghz_protocol_mercedes,
    &subghz_protocol_mic6sc2, // Microchip 6SC2 car remote
    &subghz_protocol_psa2,
    &subghz_protocol_opel_v1,
    &subghz_protocol_bmw_cas3,
    &subghz_protocol_bmw_v4,
#endif /* VALKYRIE_INCLUDE_AUTO */

#ifdef VALKYRIE_INCLUDE_GATES
    // === GATES / GARAGE / SHUTTER / BLIND + sensors & misc (valkyrie-gates / full) ===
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
    &subghz_protocol_alutech_at_4n,
    &subghz_protocol_beninca_arc,
    &subghz_protocol_came_atomo,
    &subghz_protocol_came_twee,
    &subghz_protocol_dickert_mahs,
    &subghz_protocol_ditec_gol4,
    &subghz_protocol_dooya,
    &subghz_protocol_faac_slh,
    &subghz_protocol_faac_tm,
    &subghz_protocol_hay21,
    &subghz_protocol_holtek,
    &subghz_protocol_honeywell_wdb,
    &subghz_protocol_hormann,
    &subghz_protocol_ido,
    &subghz_protocol_jarolift,
    &subghz_protocol_keyfinder,
    &subghz_protocol_kinggates_stylo_4k,
    &subghz_protocol_marantec,
    &subghz_protocol_nero_radio,
    &subghz_protocol_nero_sketch,
    &subghz_protocol_nice_flor_s,
    &subghz_protocol_nord_ice,
    &subghz_protocol_phoenix_v2,
    &subghz_protocol_power_smart,
    &subghz_protocol_revers_rb2,
    &subghz_protocol_roger,
    &subghz_protocol_secplus_v1,
    &subghz_protocol_secplus_v2,
    &subghz_protocol_somfy_keytis,
    &subghz_protocol_somfy_telis,
    &subghz_protocol_telcoma_edge,
    &subghz_protocol_treadmill37,
    &subghz_protocol_urmet,
    &subghz_protocol_keyfinder2,
    &subghz_protocol_doorbell32,
    &subghz_protocol_freezer, // 2026-11-25 KAT port (Group B)
    &subghz_protocol_cardin_s508,
    &subghz_protocol_prastel,
    &subghz_protocol_hormann_bisecur,
    &subghz_protocol_superrollo, // 2026-11-27 ported from Mayhem (HCS361 roller shutter)
    // 2026-12-15 KAT 2nd-wave (decoder+encoder): gate / garage / shutter
    &subghz_protocol_cardin_s466,
    &subghz_protocol_ht680,
    &subghz_protocol_proteco,
    &subghz_protocol_ppa,
    &subghz_protocol_markisol,
    &subghz_protocol_rojaflex,
#endif /* VALKYRIE_INCLUDE_GATES */

};

const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = subghz_protocol_registry_items,
    .size = COUNT_OF(subghz_protocol_registry_items)};
