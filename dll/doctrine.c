// Custom doctrines (competitive switch on): late German doctrines rebuilt from parts in the constructor (ui.cpp).
// The parts come from the game's own roster, set/multiplayer/units/late/units_ger.set (gamelogic.pak, stored):
//   doctrine units, blocks {"doctrine_<x>" (<template> ...) ("doctrine_tN" cool(s) d(<doctrine>) cost(<points>)) ...},
//     3 per tier and doctrine;
//   doctrine infantry, MP purchases ("squad_with<N>types_doc[_i]" ... name(<n>) d(<doctrine>) ... ) under ";//tN";
//     lines with i(<icon>) and names ending _1/_2/_3 are one purchase the game rotates through: one part here.
// A design per doctrine: units in tier slots (any unit in any tier; the cooldown is the tier's unless the unit keeps its
// own tier) and infantry purchases (each keeps its own timings). The roster file is rebuilt from the game's own copy as
// the game opens it (balance.c): every doctrine with a design on loses its own parts and gets the design's.
// A part from elsewhere (or in another tier) is a copy with its own id: the original's with "__<doctrine><tier>"
// before any "(ger)". Its name and picture are the original's (balance.c doc_names / doc_unmark).
// Designs live in goh_doctrines.ini next to the DLL: [late_ger_defensive] on=1 t1=id,id,id t2=.. t3=.. inf=key,key,..
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "goh_replay.h"

const char *const DOC_IDS[DOCTRINE_N] = {"late_ger_allround", "late_ger_allround2", "late_ger_defensive",
                                    "late_ger_irregular", "late_ger_offensive", "late_ger_support",
                                    "late_rus_allround", "late_rus_defensive", "late_rus_irregular",
                                    "late_rus_lendlease", "late_rus_support"};
const int DOC_ARMY[DOCTRINE_N] = {DOC_GER, DOC_GER, DOC_GER, DOC_GER, DOC_GER, DOC_GER, DOC_RUS, DOC_RUS, DOC_RUS, DOC_RUS, DOC_RUS};
const char *const DOC_SIDE[DOC_ARMY_N] = {"ger", "rus"};
// a doctrine's place among its army's (0..5): the digit in its copies' marks
int doc_local(int d) {
    int k = 0;
    for (int i = 0; i < d && i < DOCTRINE_N; i++) k += DOC_ARMY[i] == DOC_ARMY[d];
    return k;
}
// each army's parts are a run of the arrays: [first, first + count)
int g_doc_unit0[DOC_ARMY_N], g_doc_nunit_a[DOC_ARMY_N], g_doc_inf0[DOC_ARMY_N], g_doc_ninf_a[DOC_ARMY_N], g_doc_mp0[DOC_ARMY_N], g_doc_nmp_a[DOC_ARMY_N];
static size_t g_src_size[DOC_ARMY_N];
static uint32_t g_src_hash[DOC_ARMY_N];          // the game's roster as read at start (FNV-1a)
static uint32_t fnv(const unsigned char *p, size_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }
static const int TIER_COOL[4] = {0, 240, 300, 480};

DocUnit g_doc_units[DOC_MAX_UNITS];
int g_doc_nunits;
DocInf g_doc_infs[DOC_MAX_INFS];
int g_doc_ninfs;
volatile long g_doc_ready;                  // 1 the parts are read, -1 they could not be
static DocDesign g_designs[DOCTRINE_N];
static SRWLOCK g_lock = SRWLOCK_INIT;
static char g_dir[MAX_PATH], g_ini[MAX_PATH];
volatile long g_doc_rev;                    // bumped on every change (the UI saves, the game rebuilds)

// ---- the constructor's rules (2026-11-26; first drafts of the roles, stars and templates: tune here) ----------------
// A template (a doctrine's direction) says what kind of unit each of the 9 cells takes; a unit goes only into its own
// tier (exceptions below) and a cell of its role. Stars, a doctrine's centrepieces: one per tier, at most two per
// doctrine (one tier always without: the weak window). With two stars a star taken from elsewhere (another doctrine)
// pays +20% DP price and cooldown, +40% when the two are in neighbouring tiers. Some pairs never go together.
static const char *const STARS[] = {
    "doctrine_sdkfz251d_1_stuka", "doctrine_ferdinand_late", "doctrine_300mm_nebelwerfer42", "doctrine_wespe_late",
    "doctrine_tiger2h", "doctrine_grille", "doctrine_600mm_thor_late", "doctrine_jagdtiger", "doctrine_tiger2p",
    // Soviet Union
    "doctrine_is2", "doctrine_203mm_b4_late", "doctrine_zis6_bm8_48_late", "doctrine_300mm_bm31", "doctrine_107mm_m1910_30_late",
    "doctrine_bm31", "doctrine_t3485_44b", "doctrine_is2b",
};
static const char *const PAIRS[][2] = {
    {"doctrine_tiger2p", "doctrine_wespe_late"},
};
// a unit's role; unknown ids (a game update): support
enum { L = DOC_ROLE_LIGHT, FV = DOC_ROLE_FIREV, DR = DOC_ROLE_DROP, T = DOC_ROLE_TANK, CS = DOC_ROLE_CLOSE, AR = DOC_ROLE_ARTY,
       RK = DOC_ROLE_ROCKET, AT = DOC_ROLE_AT, CL = DOC_ROLE_CALL, S = DOC_ROLE_SUPPORT };
static const struct { const char *id; int role; } ROLES[] = {
    // tier I
    {"doctrine_sdkfz234", L}, {"doctrine_37mm_flak37_late", L}, {"doctrine_panzer2l", L}, {"doctrine_grillemk103", L},
    {"doctrine_wirbelwind", L}, {"doctrine_ostwind", L},
    {"doctrine_sdkfz234_1", FV}, {"doctrine_panzer3flamm_late", FV}, {"doctrine_panzer1f", FV}, {"doctrine_sdkfz251d_16", FV},
    {"doctrine_sdkfz251d_21", FV},
    {"doctrine_sdkfz251d_17", DR},
    {"doctrine_sdkfz234_3", AR}, {"doctrine_75mm_legebig18_late", CS}, {"doctrine_bf109_late", CL},
    {"doctrine_squad_volksgrenadieredetach(ger)", S}, {"doctrine_kettenkrad_goliath_late", S}, {"doctrine_sdkfz250a_3_late", S},
    {"doctrine_squad_ger_officer_lw_late(ger)", S},
    // tier II
    {"doctrine_panzer4j", T}, {"doctrine_sturmartillerie_unit", T},
    {"doctrine_sturmpanzer4_late", CS}, {"doctrine_150mm_sig33_late", CS},
    {"doctrine_jagdpanzer4_l48_late", AT}, {"doctrine_jagdpanzer4_l48_early", AT}, {"doctrine_88mm_flak36_late", AT},
    {"doctrine_sdkfz251d_22", AT}, {"doctrine_sdkfz234_4", AT},
    {"doctrine_wespe_late", AR}, {"doctrine_grille", AR}, {"doctrine_120mm_sgrw42_late", AR}, {"doctrine_200mm_ldgw40_late", AR},
    {"doctrine_squad_ger_signaller_late(ger)", CL}, {"doctrine_squad_ger_signaller_2_late(ger)", CL},
    {"doctrine_squad_brandenburger_late(ger)", S}, {"doctrine_fi156_late", S},
    // tier III
    {"doctrine_panzer5g", T}, {"doctrine_tiger1hunt", T}, {"doctrine_tiger2h", T}, {"doctrine_tiger2p", T},
    {"doctrine_sturmtiger", CS},
    {"doctrine_jagdpanther", AT}, {"doctrine_ferdinand_late", AT}, {"doctrine_88mm_pak43_late", AT}, {"doctrine_nashorn_late", AT},
    {"doctrine_jagdtiger", AT},
    {"doctrine_105mm_sk18_late", AR}, {"doctrine_150mm_sfh18", AR}, {"doctrine_170mm_k18_late", AR}, {"doctrine_600mm_thor_late", AR},
    {"doctrine_hummel_late", AR},
    {"doctrine_sdkfz251d_1_stuka", RK}, {"doctrine_150mm_nebelwerfer41_late", RK}, {"doctrine_300mm_nebelwerfer42", RK},
    {"doctrine_panzerwerfer42_late", RK},
    {"doctrine_bf110_late", CL},
    // Soviet Union, tier I
    {"doctrine_ba20_late", L}, {"doctrine_37mm_61k_late", L}, {"doctrine_dshk_late", L},
    {"doctrine_t60_late", FV}, {"doctrine_t70m", FV}, {"doctrine_m3a1_stuart_rus", FV}, {"doctrine_valentine7", FV},
    {"doctrine_bt7a_late", FV}, {"doctrine_t50_late", FV},
    {"doctrine_squad_scoutcar_marines", DR}, {"doctrine_squad_sapper_motorised_late", DR},
    {"doctrine_76mm_m43", CS}, {"doctrine_yak1_late", CL},
    {"doctrine_m72_snipers_late", S}, {"doctrine_squad_rus_politicalofficer_late(rus)", S},
    // Soviet Union, tier II
    {"doctrine_kv85", T}, {"doctrine_t3457_43", T}, {"doctrine_m4a2_75_late_rus", T}, {"doctrine_churchill3_valentine9", T},
    {"doctrine_t3485_44b", T}, {"doctrine_ot34_late", CS},
    {"doctrine_85mm_52k_late", AT}, {"doctrine_su85m", AT},
    {"doctrine_120mm_pm38_late", AR}, {"doctrine_107mm_m1910_30_late", AR},
    {"doctrine_t60_bm8_24_late", RK}, {"doctrine_zis6_bm8_48_late", RK},
    {"doctrine_squad_rus_signaller_late(rus)", CL}, {"doctrine_squad_heavyrecon(rus)", S}, {"doctrine_po2_late", S},
    // Soviet Union, tier III
    {"doctrine_is2", T}, {"doctrine_is2b", T}, {"doctrine_2m4a2_76_rus", T}, {"doctrine_isu152", CS},
    {"doctrine_su100", AT}, {"doctrine_100mm_bs3_scoutcar", AT}, {"doctrine_isu122s", AT},
    {"doctrine_122mm_a19_late", AR}, {"doctrine_152mm_ml20_late", AR}, {"doctrine_203mm_b4_late", AR}, {"doctrine_280mm_br5_late", AR},
    {"doctrine_300mm_bm31", RK}, {"doctrine_zis6_bm13_16_late", RK}, {"doctrine_bm31", RK}, {"doctrine_katyusha_late", RK},
    {"doctrine_il2_late", CL},
};
// units that may stand in more tiers than their own (bit 1 << tier)
static const struct { const char *id; int tiers; } TIERS_TOO[] = {
    {"doctrine_150mm_nebelwerfer41_late", 1 << 2 | 1 << 3},
};
// the templates: per tier, the roles each cell takes (bits 1 << role). Tier I follows the direction too; the 251/17
// drop (DROP) only in the motorised one.
#define R(x) (1 << DOC_ROLE_##x)
const DocTemplate DOC_TPL[DOC_TPL_N] = {
    {"Универсальное", "All-round", "Всего понемногу, ничего дважды", "A bit of everything, nothing twice",
     {{R(LIGHT), R(FIREV) | R(LIGHT), R(SUPPORT) | R(CALL)}, {R(TANK) | R(CLOSE), R(AT), R(ARTY) | R(ROCKET)}, {R(TANK), R(AT), R(ARTY) | R(ROCKET)}}},
    {"Бронетанковое", "Armoured", "Танки и огневые машины, без артиллерии", "Tanks and fire-support vehicles, no artillery",
     {{R(LIGHT), R(FIREV), R(FIREV)}, {R(TANK), R(TANK) | R(CLOSE), R(AT)}, {R(TANK), R(TANK), R(AT)}}},
    {"Артиллерийское", "Artillery", "Полевая и реактивная артиллерия, без танков", "Field and rocket artillery, no tanks",
     {{R(LIGHT), R(ARTY) | R(CLOSE), R(SUPPORT) | R(CALL)}, {R(ARTY), R(ROCKET) | R(ARTY), R(AT)}, {R(ARTY), R(ROCKET), R(AT) | R(CALL)}}},
    {"Противотанковое", "Anti-tank", "Две ПТО на тир и артиллерия, без танков", "Two anti-tank per tier and artillery, no tanks",
     {{R(LIGHT), R(LIGHT) | R(FIREV), R(SUPPORT)}, {R(AT), R(AT), R(ARTY) | R(ROCKET)}, {R(AT), R(AT), R(ARTY) | R(ROCKET)}}},
    {"Штурмовое", "Assault", "Десант, орудия близкой поддержки и танки, без ПТО", "Drop, close-support guns and tanks, no anti-tank",
     {{R(DROP), R(FIREV), R(SUPPORT)}, {R(CLOSE), R(TANK), R(CALL) | R(SUPPORT)}, {R(CLOSE) | R(TANK), R(TANK), R(ROCKET)}}},
};
#undef R
static void rules_of(DocUnit *u) {
    u->star = 0;
    u->role = S;
    u->tiers = 1 << u->tier;
    for (size_t i = 0; i < sizeof STARS / sizeof STARS[0]; i++) if (!strcmp(STARS[i], u->id)) u->star = 1;
    for (size_t i = 0; i < sizeof ROLES / sizeof ROLES[0]; i++) if (!strcmp(ROLES[i].id, u->id)) u->role = ROLES[i].role;
    for (size_t i = 0; i < sizeof TIERS_TOO / sizeof TIERS_TOO[0]; i++) if (!strcmp(TIERS_TOO[i].id, u->id)) u->tiers |= TIERS_TOO[i].tiers;
}
int doc_star(int part) { return part >= 0 && part < g_doc_nunits && g_doc_units[part].star; }
int doc_cell_takes(int tpl, int tier, int slot, int part) {      // tier 1..3
    if (part < 0 || part >= g_doc_nunits || tpl < 0 || tpl >= DOC_TPL_N) return 0;
    const DocUnit *u = &g_doc_units[part];
    return (u->tiers >> tier & 1) && (DOC_TPL[tpl].cell[tier - 1][slot] >> u->role & 1);
}
static int banned(const char *a, const char *b) {
    for (size_t i = 0; i < sizeof PAIRS / sizeof PAIRS[0]; i++)
        if ((!strcmp(PAIRS[i][0], a) && !strcmp(PAIRS[i][1], b)) || (!strcmp(PAIRS[i][0], b) && !strcmp(PAIRS[i][1], a))) return 1;
    return 0;
}
int doc_banned(int a, int b) {
    return a >= 0 && b >= 0 && a < g_doc_nunits && b < g_doc_nunits && banned(g_doc_units[a].id, g_doc_units[b].id);
}
static int pct_of(int v, int pct, int step) {         // v + pct%, rounded to step
    int x = (v * (100 + pct) + 50) / 100;
    return (x + step / 2) / step * step;
}

static void inf_score(const DocDesign *g, DocScore *o);
void doc_score(const DocDesign *g, int d, DocScore *o) {
    memset(o, 0, sizeof *o);
    int tpl = g->tpl >= 0 && g->tpl < DOC_TPL_N ? g->tpl : 0;
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) o->pair_with[t][k] = -1;
    for (int t = 0; t < 3; t++)
        for (int k = 0; k < 3; k++) {
            int p = g->unit[t][k];
            if (p < 0 || p >= g_doc_nunits) continue;
            const DocUnit *u = &g_doc_units[p];
            for (int i = 0; i < t * 3 + k; i++) if (g->unit[i / 3][i % 3] == p) o->cell_bad[t][k] |= DOC_BAD_TWICE;
            if (!(u->tiers >> (t + 1) & 1)) o->cell_bad[t][k] |= DOC_BAD_TIER;
            else if (!(DOC_TPL[tpl].cell[t][k] >> u->role & 1)) o->cell_bad[t][k] |= DOC_BAD_ROLE;
            if (u->star) { o->star_tier[t]++; o->stars++; }
        }
    o->adjacent = (o->star_tier[0] && o->star_tier[1]) || (o->star_tier[1] && o->star_tier[2]);
    for (int t = 0; t < 3; t++)
        for (int k = 0; k < 3; k++) {
            int p = g->unit[t][k];
            if (p < 0 || p >= g_doc_nunits) continue;
            const DocUnit *u = &g_doc_units[p];
            if (u->star && o->star_tier[t] > 1) o->cell_bad[t][k] |= DOC_BAD_STAR_TIER;
            if (u->star && o->stars > DOC_MAX_STARS) o->cell_bad[t][k] |= DOC_BAD_STARS;
            for (int i = 0; i < 9; i++) {
                int q = g->unit[i / 3][i % 3];
                if (q >= 0 && q != p && q < g_doc_nunits && banned(u->id, g_doc_units[q].id)) { o->cell_bad[t][k] |= DOC_BAD_PAIR; o->pair_with[t][k] = q; }
            }
            // the price and cooldown in the match
            int star_pct = u->star && o->stars >= 2 && u->doctrine != d ? (o->adjacent ? DOC_TAX_STAR_NEAR : DOC_TAX_STAR) : 0;
            int cool = u->tier == t + 1 ? u->cool : TIER_COOL[t + 1];
            o->tax[t][k] = star_pct;
            o->cost[t][k] = star_pct ? pct_of(u->cost, star_pct, 5) : u->cost;
            o->cool[t][k] = star_pct ? pct_of(cool, star_pct, 10) : cool;
            o->bad |= o->cell_bad[t][k];
        }
    inf_score(g, o);
}

// ---- reading the game's files ---------------------------------------------------------------------------
unsigned char *game_pak_read(const char *pak, const char *name, size_t *n);   // pvp.c: an entry stored in a pak

static unsigned char *game_file(const char *pak_rel, const char *name, size_t *n) {
    char pak[MAX_PATH];
    snprintf(pak, sizeof pak, "%s..\\..\\%s", g_dir, pak_rel);
    return game_pak_read(pak, name, n);
}

// a line: [b, e) without its \r\n
typedef struct { const char *b, *e; } Line;

static int starts(const char *b, const char *e, const char *s) {
    size_t k = strlen(s);
    return (size_t)(e - b) >= k && !memcmp(b, s, k);
}
static const char *find(const char *b, const char *e, const char *s) {
    size_t k = strlen(s);
    for (const char *p = b; p + k <= e; p++) if (!memcmp(p, s, k)) return p;
    return NULL;
}
// the text inside "key(" ... ")" in [b, e)
static int field(const char *b, const char *e, const char *key, char *out, size_t cap) {
    const char *p = find(b, e, key);
    if (!p) return 0;
    p += strlen(key);
    const char *q = p;
    while (q < e && *q != ')') q++;
    if (q >= e || (size_t)(q - p) >= cap) return 0;
    memcpy(out, p, (size_t)(q - p));
    out[q - p] = 0;
    return 1;
}
static int doctrine_index(const char *id) {
    for (int i = 0; i < DOCTRINE_N; i++) if (!strcmp(id, DOC_IDS[i])) return i;
    return -1;
}

static Line *split(const char *t, size_t n, int *count) {
    int k = 1;
    for (size_t i = 0; i < n; i++) k += t[i] == '\n';
    Line *l = malloc(sizeof(Line) * (size_t)k);
    if (!l) return NULL;
    int j = 0;
    const char *b = t, *end = t + n;
    for (const char *p = t; p <= end; p++)
        if (p == end || *p == '\n') {
            const char *e = p;
            if (e > b && e[-1] == '\r') e--;
            l[j].b = b; l[j].e = e; j++;
            b = p + 1;
        }
    *count = j;
    return l;
}

// "( III )" in "("doctrine_t3" cool(480) d(late_ger_x) cost(85))"
static int tier_part(const char *b, const char *e, const char **pb, const char **pe, int *tier, int *cool, char *doc, size_t dcap, int *cost) {
    const char *p = find(b, e, "(\"doctrine_t");
    if (!p || p + 13 > e) return 0;
    *tier = p[12] - '0';
    if (*tier < 1 || *tier > 3) return 0;
    const char *q = p;
    while (q < e && !(q[0] == ')' && q + 1 < e && q[1] == ')')) q++;
    if (q >= e) return 0;
    char c[16];
    if (!field(p, q + 2, "cool(", c, sizeof c) || !field(p, q + 2, " d(", doc, dcap)) return 0;
    *cool = atoi(c);
    if (!field(p, q + 2, "cost(", c, sizeof c)) return 0;
    *cost = atoi(c);
    *pb = p; *pe = q + 2;
    return 1;
}


// ---- infantry (MP purchases): classes, tier cells (2026-11-26; first drafts: tune here) ---------------------
// A roster is either even (good squads in every tier, no elite) or elite (at most DOC_INF_MAX_ELITE elite squads, the
// rest normal ones). A squad stands only in a cell of its own tier ("3+" is III) and once (by its name).
const int DOC_INF_TIER[DOC_MAX_INF_SLOTS] = {1, 1, 2, 2, 2, 3, 3, 3, 4, 4};
static const struct { const char *key; int cls; } INF_CLASS[] = {
    // elite
    {"squad_pzlehr_pio_late_all2", DOC_INF_ELITE}, {"squad_pzlehr_pz_sturmgren_late_all2", DOC_INF_ELITE},
    {"squad_pzlehr_pzgren_late_all2", DOC_INF_ELITE}, {"squad_pzlehr_pzgren_late_mech_all2", DOC_INF_ELITE},
    {"squad_pzlehr_pz_sturmgren_late_mech_all2", DOC_INF_ELITE}, {"squad_pz_pio_gd_late_off", DOC_INF_ELITE},
    {"squad_pzgren_gd_late_off", DOC_INF_ELITE}, {"squad_fallschirm_late_irr", DOC_INF_ELITE}, {"squad_fallschirm_late_off", DOC_INF_ELITE},
    {"squad_fallschirm_pio_late_irr", DOC_INF_ELITE}, {"squad_sturmjager_late_off", DOC_INF_ELITE}, {"squad_begleit_sturm_late_sup", DOC_INF_ELITE},
    // good
    {"squad_volksg_sturm_late_all", DOC_INF_GOOD}, {"squad_volksg_h_sturm_late_all", DOC_INF_GOOD}, {"squad_fus_smg_late_all", DOC_INF_GOOD},
    {"squad_jager_late_all", DOC_INF_GOOD}, {"squad_jager_late_irr", DOC_INF_GOOD}, {"squad_gebirgs_recon_late_all", DOC_INF_GOOD},
    {"squad_gebirgs_late_all", DOC_INF_GOOD}, {"squad_gebirgs_late_def", DOC_INF_GOOD}, {"squad_gebirgs_late_sup", DOC_INF_GOOD},
    {"squad_pzgren_late_def", DOC_INF_GOOD}, {"squad_pzgren_late_off", DOC_INF_GOOD}, {"squad_pio_late_def", DOC_INF_GOOD},
    {"squad_fusilier_late_def", DOC_INF_GOOD}, {"squad_blau_late_def", DOC_INF_GOOD}, {"squad_lw_jager_late_irr", DOC_INF_GOOD},
    {"squad_lw_pio_late_irr", DOC_INF_GOOD}, {"squad_fallschirm_recon_late_irr", DOC_INF_GOOD}, {"squad_pz_sturmgren_late_off", DOC_INF_GOOD},
    {"squad_pz_pio_late_off", DOC_INF_GOOD}, {"squad_begleitgren_late_off", DOC_INF_GOOD}, {"squad_sturmgren_late_sup", DOC_INF_GOOD},
    {"squad_h_sturmgren_late_sup", DOC_INF_GOOD}, {"squad_begleit_pio_late_sup", DOC_INF_GOOD}, {"squad_pzlehr_recon_late_all2", DOC_INF_GOOD},
    // Soviet Union: elite
    {"squad_elite_guard_rifle_late_all", DOC_INF_ELITE}, {"squad_elite_guard_rifle_late_irr", DOC_INF_ELITE},
    {"squad_elite_guard_rifle_late_sup", DOC_INF_ELITE}, {"squad_elite_guard_smg_late_sup", DOC_INF_ELITE},
    {"squad_guard_marine_late_def", DOC_INF_ELITE}, {"squad_assault_eng_late_all", DOC_INF_ELITE},
    {"squad_assault_eng_flame_at_late_all", DOC_INF_ELITE}, {"squad_assault_eng_late_irr", DOC_INF_ELITE},
    {"squad_assault_eng_late_sup", DOC_INF_ELITE},
    // Soviet Union: good
    {"squad_guard_rifle_late_all", DOC_INF_GOOD}, {"squad_guard_rifle_late_irr", DOC_INF_GOOD}, {"squad_guard_rifle_late_sup", DOC_INF_GOOD},
    {"squad_guard_smg_late_sup", DOC_INF_GOOD}, {"squad_smg_late_all", DOC_INF_GOOD}, {"squad_smg_late_len", DOC_INF_GOOD},
    {"squad_smg_late_sup", DOC_INF_GOOD}, {"squad_sap_late_all", DOC_INF_GOOD}, {"squad_sap_late_def", DOC_INF_GOOD},
    {"squad_marine_late_def", DOC_INF_GOOD}, {"squad_vet_partisan_rifle_late_irr", DOC_INF_GOOD}, {"squad_vet_partisan_smg_late_irr", DOC_INF_GOOD},
    {"squad_cav_late_len", DOC_INF_GOOD}, {"squad_guard_cav_late_len", DOC_INF_GOOD}, {"squad_mountain_cav_late_def", DOC_INF_GOOD},
    {"squad_mountain_cav_late_len", DOC_INF_GOOD}, {"squad_recon_late_def", DOC_INF_GOOD}, {"squad_recon_late_irr", DOC_INF_GOOD},
    {"squad_recon_late_len", DOC_INF_GOOD}, {"squad_recon_late_sup", DOC_INF_GOOD},
};
// a squad's class: the table, else normal
static void inf_rules_of(DocInf *f) {
    f->cls = DOC_INF_NORMAL;
    for (size_t i = 0; i < sizeof INF_CLASS / sizeof INF_CLASS[0]; i++) if (!strcmp(INF_CLASS[i].key, f->key)) f->cls = INF_CLASS[i].cls;
}
int doc_inf_takes(int slot, int part) {
    return part >= 0 && part < g_doc_ninfs && slot >= 0 && slot < DOC_MAX_INF_SLOTS && g_doc_infs[part].tier == DOC_INF_TIER[slot];
}

static void inf_score(const DocDesign *g, DocScore *o) {
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) {
        int p = g->inf[k];
        if (p < 0 || p >= g_doc_ninfs) continue;
        const DocInf *f = &g_doc_infs[p];
        o->inf_n++;
        o->inf_good += f->cls == DOC_INF_GOOD;
        o->inf_elite += f->cls == DOC_INF_ELITE;
        if (f->tier != DOC_INF_TIER[k]) o->inf_bad[k] |= DOC_BAD_INF_TIER;
        for (int j = 0; j < k; j++) {
            int q = g->inf[j];
            if (q >= 0 && q < g_doc_ninfs && (q == p || !strcmp(g_doc_infs[q].name, f->name))) o->inf_bad[k] |= DOC_BAD_TWICE;
        }
    }
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) {
        int p = g->inf[k];
        if (p < 0 || p >= g_doc_ninfs) continue;
        const DocInf *f = &g_doc_infs[p];
        if (o->inf_elite && o->inf_good && f->cls != DOC_INF_NORMAL) o->inf_bad[k] |= DOC_BAD_INF_MIX;
        if (o->inf_elite > DOC_INF_MAX_ELITE && f->cls == DOC_INF_ELITE) o->inf_bad[k] |= DOC_BAD_INF_ELITE;
        o->bad |= o->inf_bad[k];
    }
}

// the parts of the roster text t (the game's own file)
static int read_parts(const char *t, size_t n, int army, DocUnit *units, int *nu, DocInf *infs, int *ni) {
    int nl;
    Line *l = split(t, n, &nl);
    if (!l) return 0;
    *nu = *ni = 0;
    int tier = 0;
    for (int i = 0; i < nl; i++) {
        const char *b = l[i].b, *e = l[i].e;
        if (starts(b, e, "{\"doctrine_")) {
            int j = i;
            while (j < nl && !(l[j].b < l[j].e && l[j].b[0] == '}')) j++;
            if (j >= nl) break;
            int t1, cool, cost;
            char doc[48];
            const char *pb, *pe;
            if (tier_part(b, l[j].e, &pb, &pe, &t1, &cool, doc, sizeof doc, &cost) && doctrine_index(doc) >= 0 &&
                DOC_ARMY[doctrine_index(doc)] == army && *nu < DOC_MAX_UNITS) {
                DocUnit *u = &units[(*nu)++];
                memset(u, 0, sizeof *u);
                const char *q = b + 2;
                while (q < e && *q != '"') q++;
                snprintf(u->id, sizeof u->id, "%.*s", (int)(q - b - 2), b + 2);
                u->doctrine = doctrine_index(doc); u->tier = t1; u->cool = cool; u->cost = cost;
                rules_of(u);
                u->start = (int)(b - t); u->end = (int)(l[j].e - t);
                if (u->end < (int)n && t[u->end] == '\r') u->end++;
                if (u->end < (int)n && t[u->end] == '\n') u->end++;
            }
            i = j;
            continue;
        }
        const char *s = b;
        while (s < e && (*s == ' ' || *s == '\t')) s++;
        if (starts(s, e, ";//t") && s + 4 < e && s[4] >= '1' && s[4] <= '4') { tier = s[4] - '0'; continue; }
        // squads on foot, and squads in their own vehicle ("squad_vehicle_with8types_doc": Pz-Lehr in a 251)
        if ((!starts(b, e, "(\"squad_with") && !starts(b, e, "(\"squad_vehicle_with")) || !find(b, e, "_doc")) continue;
        char name[80], doc[48], cd[16], ic[16];
        if (!field(b, e, "name(", name, sizeof name) || !field(b, e, " d(", doc, sizeof doc) || doctrine_index(doc) < 0 ||
            DOC_ARMY[doctrine_index(doc)] != army) continue;
        // a rotating purchase: name_1.._3 and an icon, one part
        char key[80];
        snprintf(key, sizeof key, "%s", name);
        size_t k = strlen(key);
        int grouped = field(b, e, " i(", ic, sizeof ic) && k > 2 && key[k - 2] == '_' && key[k - 1] >= '1' && key[k - 1] <= '9';
        if (grouped) key[k - 2] = 0;
        DocInf *f = NULL;
        if (grouped && *ni && !strcmp(infs[*ni - 1].key, key) && infs[*ni - 1].doctrine == doctrine_index(doc)) f = &infs[*ni - 1];
        if (!f) {
            if (*ni >= DOC_MAX_INFS) continue;
            f = &infs[(*ni)++];
            memset(f, 0, sizeof *f);
            snprintf(f->key, sizeof f->key, "%s", key);
            f->doctrine = doctrine_index(doc);
            f->tier = tier;
            f->cd = field(b, e, "cd(", cd, sizeof cd) ? atoi(cd) : 0;
            inf_rules_of(f);
        }
        if (f->nlines < 4) {
            f->line_off[f->nlines] = (int)(b - t);
            f->line_len[f->nlines] = (int)(e - b);
            snprintf(f->names[f->nlines], sizeof f->names[0], "%s", name);
            f->nlines++;
        }
    }
    free(l);
    return *nu > 0;
}

// ---- names and pictures, for the constructor ---------------------------------------------------------------
// "desc/squad/<id>" in the game's .pot: the text without colour tags and the tier in front
static void pot_key_name(const char *pot, size_t n, const char *prefix, const char *id, char *out, size_t cap) {
    char key[160];
    snprintf(key, sizeof key, "msgctxt \"%s%s\"", prefix, id);
    const char *p = pot ? find(pot, pot + n, key) : NULL;
    out[0] = 0;
    if (!p) return;
    p = find(p, pot + n, "msgid \"");
    if (!p) return;
    p += 7;
    size_t o = 0;
    int lead = 1;
    while (p < pot + n && *p != '"' && *p != '\n' && o + 1 < cap) {
        if (*p == '<') { while (p < pot + n && *p != '>' && *p != '\n') p++; p++; continue; }
        if (lead && (*p == ' ')) { p++; continue; }
        if (lead && *p == '(') {                                    // "( III )", "(2)": the tier mark
            const char *q = p;
            while (q < pot + n && *q != ')' && *q != '\n') q++;
            if (q - p <= 8) { p = q + 1; continue; }
        }
        // "1. " of a rotation (not the "7." of "7.5cm")
        if (lead && p[0] >= '1' && p[0] <= '9' && p + 2 < pot + n && p[1] == '.' && p[2] == ' ') { p += 2; continue; }
        lead = 0;
        out[o++] = *p++;
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}

// scene/unit_icon/<id>.ebm names its first frame; else <id>_00.tga
static void icon_of(const char *id, char *out, size_t cap) {
    char name[160];
    size_t n = 0;
    snprintf(name, sizeof name, "scene/unit_icon/%s.ebm", id);
    unsigned char *f = game_file("resource\\interface\\scene.pak", name, &n);
    out[0] = 0;
    if (f) {
        const char *p = find((const char *)f, (const char *)f + n, "{frame \"");
        if (p) {
            p += 8;
            const char *q = p;
            while (q < (const char *)f + n && *q != '"') q++;
            snprintf(out, cap, "scene/unit_icon/%.*s", (int)(q - p), p);
        }
        free(f);
    }
    if (!out[0]) snprintf(out, cap, "scene/unit_icon/%s_00.tga", id);
}

static void pot_name(const char *pot, size_t n, const char *id, char *out, size_t cap) { pot_key_name(pot, n, "desc/squad/", id, out, cap); }

// no name in the game's texts: one made from the id ("doctrine_kettenkrad_goliath_late" -> "Kettenkrad goliath")
static void id_name(const char *id, char *out, size_t cap) {
    if (!strncmp(id, "doctrine_", 9)) id += 9;
    if (!strncmp(id, "squad_", 6)) id += 6;
    size_t o = 0;
    for (const char *p = id; *p && *p != '(' && o + 1 < cap; p++) {
        if (!strncmp(p, "_late", 5) && (p[5] == 0 || p[5] == '_' || p[5] == '(')) break;
        out[o++] = *p == '_' ? ' ' : *p;
    }
    out[o] = 0;
    if (out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
}

static int read_mps(const char *t, size_t n, int army, DocMp *mps, int *nm);

// the constructor's parts: read once (a worker thread, at start), army after army
static DWORD WINAPI load_parts(void *arg) {
    (void)arg;
    static DocUnit units[DOC_MAX_UNITS];
    static DocInf infs[DOC_MAX_INFS];
    static DocMp mps[DOC_MAX_MPS];
    g_doc_nunits = g_doc_ninfs = g_doc_nmps = 0;
    for (int army = 0; army < DOC_ARMY_N; army++) {
        const char *side = DOC_SIDE[army];
        char path[128];
        size_t n = 0, pn = 0, sn = 0, vn = 0;
        snprintf(path, sizeof path, "set/multiplayer/units/late/units_%s.set", side);
        unsigned char *t = game_file("resource\\gamelogic.pak", path, &n);
        int nu = 0, ni = 0, nm = 0;
        if (!t || !read_parts((const char *)t, n, army, units, &nu, infs, &ni) ||
            g_doc_nunits + nu > DOC_MAX_UNITS || g_doc_ninfs + ni > DOC_MAX_INFS) {
            rc_log("doctrine: the late %s roster could not be read: no constructor", side);
            free(t);
            g_doc_ready = -1;
            return 0;
        }
        read_mps((const char *)t, n, army, mps, &nm);
        if (g_doc_nmps + nm > DOC_MAX_MPS) nm = DOC_MAX_MPS - g_doc_nmps;
        g_src_size[army] = n;
        g_src_hash[army] = fnv(t, n);
        free(t);
        g_doc_unit0[army] = g_doc_nunits; g_doc_nunit_a[army] = nu;
        g_doc_inf0[army] = g_doc_ninfs; g_doc_ninf_a[army] = ni;
        g_doc_mp0[army] = g_doc_nmps; g_doc_nmp_a[army] = nm;
        char pot[160];
        snprintf(pot, sizeof pot, "default/interface/text/desc/desc_squad_doctrines_%s.pot", side);
        unsigned char *pd = game_file("localizations\\default.pak", pot, &pn);
        snprintf(pot, sizeof pot, "default/interface/text/desc/desc_squad_%s.pot", side);
        unsigned char *ps = game_file("localizations\\default.pak", pot, &sn);
        snprintf(pot, sizeof pot, "default/interface/text/desc/desc_vehicles_%s.pot", side);
        unsigned char *pv = game_file("localizations\\default.pak", pot, &vn);
        for (int i = 0; i < nu; i++) {
            DocUnit *u = &units[i];
            pot_name((const char *)pd, pn, u->id, u->name, sizeof u->name);
            if (!u->name[0]) id_name(u->id, u->name, sizeof u->name);
            icon_of(u->id, u->icon, sizeof u->icon);
            g_doc_units[g_doc_nunits++] = *u;
        }
        for (int i = 0; i < ni; i++) {
            DocInf *f = &infs[i];
            char id[96];
            snprintf(id, sizeof id, "%s(%s)", f->names[0], side);
            pot_name((const char *)ps, sn, id, f->name, sizeof f->name);
            if (!f->name[0]) id_name(f->key, f->name, sizeof f->name);
            icon_of(id, f->icon, sizeof f->icon);
            g_doc_infs[g_doc_ninfs++] = *f;
        }
        for (int i = 0; i < nm; i++) {
            DocMp *m = &mps[i];
            pot_key_name((const char *)pv, vn, "desc/entity/", m->id, m->name, sizeof m->name);
            if (!m->name[0]) snprintf(m->name, sizeof m->name, "%s", m->id);
            icon_of(m->id, m->icon, sizeof m->icon);
            g_doc_mps[g_doc_nmps++] = *m;
        }
        free(pd); free(ps); free(pv);
        rc_log("doctrine: constructor parts (%s): %d doctrine units, %d infantry purchases, %d MP purchases for discounts", side, nu, ni, nm);
    }
    g_doc_ready = 1;
    return 0;
}

// the late roster the game opens: its army (-1 not one), and whether it holds the game's own file
int doc_roster_army(const char *path, size_t n) {
    for (int a = 0; a < DOC_ARMY_N; a++) {
        char tail[32];
        size_t k = (size_t)snprintf(tail, sizeof tail, "late/units_%s.set", DOC_SIDE[a]);
        if (n >= k && !_strnicmp(path + n - k, tail, k)) return a;
    }
    return -1;
}
int doc_is_game_roster(int army, const unsigned char *b, size_t n) {
    return army >= 0 && army < DOC_ARMY_N && g_doc_ready > 0 && n == g_src_size[army] && fnv(b, n) == g_src_hash[army];
}

// ---- designs ------------------------------------------------------------------------------------------
static int unit_by_id(const char *id, int army) {
    for (int i = 0; i < g_doc_nunits; i++) if (DOC_ARMY[g_doc_units[i].doctrine] == army && !strcmp(g_doc_units[i].id, id)) return i;
    return -1;
}
static int inf_by_key(const char *key, int army) {
    for (int i = 0; i < g_doc_ninfs; i++) if (DOC_ARMY[g_doc_infs[i].doctrine] == army && !strcmp(g_doc_infs[i].key, key)) return i;
    return -1;
}

// squads (parts, n of them) into the free cells of their tiers, in order; those without a cell stay out
static void inf_into_tiers(DocDesign *g, const int *list, int n) {
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) g->inf[k] = -1;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++)
            if (g->inf[k] < 0 && doc_inf_takes(k, list[i])) { g->inf[k] = list[i]; break; }
}

// a design as the game has it (its doctrine's own parts)
void doc_vanilla(int d, DocDesign *out) {
    memset(out, 0, sizeof *out);
    for (int t = 0; t < 3; t++) for (int s = 0; s < 3; s++) out->unit[t][s] = -1;
    for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) out->inf[k] = -1;
    for (int k = 0; k < DOC_MAX_DISC; k++) out->disc[k] = -1;
    int fill[3] = {0, 0, 0}, ni = 0;
    for (int i = 0; i < g_doc_nunits; i++) {
        const DocUnit *u = &g_doc_units[i];
        if (u->doctrine == d && fill[u->tier - 1] < 3) out->unit[u->tier - 1][fill[u->tier - 1]++] = i;
    }
    int list[DOC_MAX_INFS];
    for (int i = 0; i < g_doc_ninfs; i++) if (g_doc_infs[i].doctrine == d) list[ni++] = i;
    inf_into_tiers(out, list, ni);
}

void doc_get(int d, DocDesign *out) {
    AcquireSRWLockShared(&g_lock);
    *out = g_designs[d];
    ReleaseSRWLockShared(&g_lock);
}

static void save(void) {
    for (int d = 0; d < DOCTRINE_N; d++) {
        const DocDesign *g = &g_designs[d];
        char v[2048];
        WritePrivateProfileStringA(DOC_IDS[d], "on", g->on ? "1" : "0", g_ini);
        char tv[8];
        snprintf(tv, sizeof tv, "%d", g->tpl);
        WritePrivateProfileStringA(DOC_IDS[d], "template", tv, g_ini);
        for (int t = 0; t < 3; t++) {
            v[0] = 0;
            for (int s = 0; s < 3; s++) {
                if (s) strcat(v, ",");
                strcat(v, g->unit[t][s] >= 0 ? g_doc_units[g->unit[t][s]].id : "-");
            }
            char key[4] = {'t', (char)('1' + t), 0};
            WritePrivateProfileStringA(DOC_IDS[d], key, v, g_ini);
        }
        v[0] = 0;
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) {
            if (k) strcat(v, ",");
            strcat(v, g->inf[k] >= 0 ? g_doc_infs[g->inf[k]].key : "-");
        }
        WritePrivateProfileStringA(DOC_IDS[d], "inf", v, g_ini);
        v[0] = 0;
        for (int k = 0; k < DOC_MAX_DISC; k++) {
            if (k) strcat(v, ",");
            strcat(v, g->disc[k] >= 0 && g->disc[k] < g_doc_nmps ? g_doc_mps[g->disc[k]].id : "-");
        }
        WritePrivateProfileStringA(DOC_IDS[d], "discount", v, g_ini);
    }
}

void doc_set(int d, const DocDesign *in) {
    AcquireSRWLockExclusive(&g_lock);
    g_designs[d] = *in;
    save();
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedIncrement(&g_doc_rev);
}

int doc_any_on(void) {
    int on = 0;
    AcquireSRWLockShared(&g_lock);
    for (int d = 0; d < DOCTRINE_N; d++) on |= g_designs[d].on;
    ReleaseSRWLockShared(&g_lock);
    return on;
}

static void load(void) {
    for (int d = 0; d < DOCTRINE_N; d++) {
        DocDesign *g = &g_designs[d];
        doc_vanilla(d, g);                       // no design yet: empty cells, the game's infantry
        for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) g->unit[t][k] = -1;
        char v[2048];
        if (!GetPrivateProfileStringA(DOC_IDS[d], "t1", "", v, sizeof v, g_ini)) continue;
        g->on = GetPrivateProfileIntA(DOC_IDS[d], "on", 0, g_ini) != 0;
        g->tpl = GetPrivateProfileIntA(DOC_IDS[d], "template", 0, g_ini);
        if (g->tpl < 0 || g->tpl >= DOC_TPL_N) g->tpl = 0;
        for (int t = 0; t < 3; t++) {
            char key[4] = {'t', (char)('1' + t), 0};
            GetPrivateProfileStringA(DOC_IDS[d], key, "", v, sizeof v, g_ini);
            char *ctx = NULL, *tok = strtok_s(v, ",", &ctx);
            for (int s = 0; s < 3; s++, tok = tok ? strtok_s(NULL, ",", &ctx) : NULL)
                g->unit[t][s] = tok ? unit_by_id(tok, DOC_ARMY[d]) : -1;
        }
        GetPrivateProfileStringA(DOC_IDS[d], "inf", "", v, sizeof v, g_ini);
        char *ctx = NULL, *tok = strtok_s(v, ",", &ctx);
        int list[DOC_MAX_INF_SLOTS], n = 0;
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++, tok = tok ? strtok_s(NULL, ",", &ctx) : NULL) {
            int p = tok ? inf_by_key(tok, DOC_ARMY[d]) : -1;
            g->inf[k] = p;
            if (p >= 0) list[n++] = p;
        }
        // a design from before the tier cells: its squads into the cells of their tiers
        int fits = 1;
        for (int k = 0; k < DOC_MAX_INF_SLOTS; k++) if (g->inf[k] >= 0 && !doc_inf_takes(k, g->inf[k])) fits = 0;
        if (!fits) inf_into_tiers(g, list, n);
        GetPrivateProfileStringA(DOC_IDS[d], "discount", "", v, sizeof v, g_ini);
        ctx = NULL;
        tok = strtok_s(v, ",", &ctx);
        for (int k = 0; k < DOC_MAX_DISC; k++, tok = tok ? strtok_s(NULL, ",", &ctx) : NULL) {
            g->disc[k] = -1;
            for (int m = 0; tok && m < g_doc_nmps; m++) if (g_doc_mps[m].army == DOC_ARMY[d] && !strcmp(g_doc_mps[m].id, tok)) g->disc[k] = m;
        }
    }
}

static DWORD WINAPI start(void *arg) {
    load_parts(arg);
    if (g_doc_ready > 0) {
        AcquireSRWLockExclusive(&g_lock);
        load();
        ReleaseSRWLockExclusive(&g_lock);
        int on = 0;
        for (int d = 0; d < DOCTRINE_N; d++) on += g_designs[d].on;
        rc_log("doctrine: %d custom doctrine(s) on (%s)", on, g_ini);
    }
    return 0;
}

void doc_init(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    snprintf(g_ini, sizeof g_ini, "%sgoh_doctrines.ini", dir);
    HANDLE h = CreateThread(NULL, 0, start, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

// ---- the roster rebuilt -----------------------------------------------------------------------------------
typedef struct { char *p; size_t n, cap; int bad; } Buf;
static void add(Buf *b, const void *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t c = (b->cap ? b->cap * 2 : 65536);
        while (c < b->n + n + 1) c *= 2;
        char *q = realloc(b->p, c);
        if (!q) { b->bad = 1; return; }
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
}
static void adds(Buf *b, const char *s) { add(b, s, strlen(s)); }


// ---- MP purchases a doctrine may have cheaper (2026-11-26; the list and the discounts: tune here) -------------------
// Guns, emplacements, halftracks and armoured cars bought for manpower, never tanks. Every late German doctrine sees
// the same purchases, and no field hides one for a single doctrine; so when any custom doctrine takes a discount on
// one, the game's purchase is hidden from players ({not_for_player_sale 1}: bots may still buy it) and each of the six
// doctrines gets its own copy ({doctrine x}), the same vehicle (content "<id> (crew)"): the discounted ones cheaper.
// A copy's id is the original's + "__<doctrine>0" (its name and picture: the original's, balance.c).
static const struct { const char *id; int pct; } MP_DISCOUNT[] = {
    {"mg42_lafette", 15}, {"20mm_flak30", 15}, {"20mm_flakvierling38", 10}, {"28mm_pzb41", 15}, {"37mm_pak36_late", 15},
    {"50mm_pak38_late", 15}, {"75mm_pak40", 10}, {"80mm_sgrw34", 15}, {"75mm_leig18", 15}, {"105mm_lefh18", 10},
    {"105mm_lefh18_40", 10}, {"sdkfz251d_1", 10}, {"sdkfz221", 15}, {"blitz3_6_flak30", 15}, {"sdkfz222a", 10}, {"sdkfz231", 10},
    // Soviet Union
    {"sg43_stand", 15}, {"dshk_stan", 15}, {"25mm_72k", 15}, {"45mm_m42", 15}, {"57mm_zis2_late", 10}, {"76mm_zis3", 10},
    {"82mm_bm37", 15}, {"76mm_m1927_late", 15}, {"122mm_m30", 10}, {"ba64", 15}, {"ba10", 10}, {"zis5_dshk", 15}, {"gaz_aaa_72k", 15},
};
DocMp g_doc_mps[DOC_MAX_MPS];
int g_doc_nmps;
int doc_mp_listed(const char *id, size_t n) {
    for (size_t i = 0; i < sizeof MP_DISCOUNT / sizeof MP_DISCOUNT[0]; i++)
        if (strlen(MP_DISCOUNT[i].id) == n && !memcmp(MP_DISCOUNT[i].id, id, n)) return 1;
    return 0;
}
int doc_mp_price(int m) {                       // the discounted price (round_multiple 5, as the game rounds)
    if (m < 0 || m >= g_doc_nmps) return 0;
    int x = (g_doc_mps[m].cost * (100 - g_doc_mps[m].pct) + 50) / 100;
    return (x + 2) / 5 * 5;
}

// the listed purchases of the roster text t: {"<id>"\n\t("vehicle"|"vehicle2" ... cost(N))\n}
static int read_mps(const char *t, size_t n, int army, DocMp *mps, int *nm) {
    int nl;
    Line *l = split(t, n, &nl);
    if (!l) return 0;
    *nm = 0;
    for (int i = 0; i + 1 < nl; i++) {
        const char *b = l[i].b, *e = l[i].e;
        if (!starts(b, e, "{\"")) continue;
        const char *q = b + 2;
        while (q < e && *q != '"') q++;
        if (q >= e || !doc_mp_listed(b + 2, (size_t)(q - b - 2))) continue;
        int j = i + 1;
        while (j < nl && !(l[j].b < l[j].e && l[j].b[0] == '}')) j++;
        if (j >= nl || *nm >= DOC_MAX_MPS) continue;
        const char *bb = l[i + 1].b, *be = l[j].b;               // the template line(s)
        const char *tl = bb;
        while (tl < be && (*tl == ' ' || *tl == '\t')) tl++;
        int two = starts(tl, be, "(\"vehicle2\"");
        if (!two && !starts(tl, be, "(\"vehicle\"")) { i = j; continue; }
        DocMp *m = &mps[*nm];
        memset(m, 0, sizeof *m);
        snprintf(m->id, sizeof m->id, "%.*s", (int)(q - b - 2), b + 2);
        m->army = army;
        char v[32];
        int ok = field(bb, be, "side(", m->side, sizeof m->side) && field(bb, be, "period(", m->period, sizeof m->period) &&
                 field(bb, be, " t(", m->tags, sizeof m->tags) && field(bb, be, " g(", m->group, sizeof m->group) &&
                 field(bb, be, " b(", m->button, sizeof m->button);
        if (ok && field(bb, be, "cd(", v, sizeof v)) m->cd = atoi(v); else ok = 0;
        if (ok && field(bb, be, "ci(", v, sizeof v)) m->ci = atoi(v); else ok = 0;
        if (ok && field(bb, be, "cw(", v, sizeof v)) m->cw = atoi(v); else ok = 0;
        if (ok && field(bb, be, "cp(", v, sizeof v)) m->cp = atoi(v); else ok = 0;
        if (ok && field(bb, be, "cost(", v, sizeof v)) m->cost = atoi(v); else ok = 0;
        if (ok) ok = two ? field(bb, be, "crew1(", m->crew[0], sizeof m->crew[0]) && field(bb, be, "crew2(", m->crew[1], sizeof m->crew[1])
                         : field(bb, be, "crew(", m->crew[0], sizeof m->crew[0]);
        if (!ok) { i = j; continue; }
        for (size_t k = 0; k < sizeof MP_DISCOUNT / sizeof MP_DISCOUNT[0]; k++) if (!strcmp(MP_DISCOUNT[k].id, m->id)) m->pct = MP_DISCOUNT[k].pct;
        m->close = (int)(l[j].b - t);
        m->end = (int)(l[j].e - t);
        if (m->end < (int)n && t[m->end] == '\r') m->end++;
        if (m->end < (int)n && t[m->end] == '\n') m->end++;
        (*nm)++;
        i = j;
    }
    free(l);
    return 1;
}

// a purchase's copy for doctrine d at price
static void put_mp_copy(Buf *b, const DocMp *m, int d, int price) {
    char x[1024];
    char content[200];
    if (m->crew[1][0]) snprintf(content, sizeof content, "%s ( mp/%s/%s/%s mp/%s/%s/%s )", m->id, m->side, m->period, m->crew[0], m->side, m->period, m->crew[1]);
    else snprintf(content, sizeof content, "%s ( mp/%s/%s/%s )", m->id, m->side, m->period, m->crew[0]);
    snprintf(x, sizeof x,
             "{\"%s__%d0\"\r\n"
             "\t{charge {delay %d} {interval %d}}\r\n"
             "\t{tags \"all %s %s %s\"}\r\n"
             "\t{group \"%s\"}\r\n"
             "\t{button \"%s\"}\r\n"
             "\t{cost %d}\r\n"
             "\t{score (* %d 0.05)}\r\n"
             "\t{cw %d}\r\n"
             "\t{cp %d}\r\n"
             "\t{content \"%s\"}\r\n"
             "\t{squad_cost_factor 1}\r\n"
             "\t{round_multiple 5.0}\r\n"
             "\t{doctrine %s}\r\n"
             "}\r\n",
             m->id, doc_local(d), m->cd, m->ci, m->tags, m->side, m->period, m->group, m->button, price, price, m->cw, m->cp, content, DOC_IDS[d]);
    adds(b, x);
}

// an id with the mark of a copy: "__<doctrine><tier>" before any "(ger)"
static void marked(const char *id, int d, int t, char *out, size_t cap) {
    size_t k = strlen(id);
    int side = k > 5 && id[k - 5] == '(' && id[k - 1] == ')';           // "(ger)", "(rus)"
    snprintf(out, cap, "%.*s__%d%d%s", (int)(side ? k - 5 : k), id, doc_local(d), t, side ? id + k - 5 : "");
}

// one doctrine unit put in doctrine d, tier t, at a DP price and cooldown (doc_score)
static void put_unit(Buf *b, const char *src, const DocUnit *u, int d, int t, int price, int cooldown) {
    const char *ub = src + u->start, *ue = src + u->end;
    const char *pb, *pe;
    int t0, cool, cost;
    char doc[48];
    if (!tier_part(ub, ue, &pb, &pe, &t0, &cool, doc, sizeof doc, &cost)) return;
    if (u->doctrine != d || u->tier != t) {
        char id[128];
        marked(u->id, d, t, id, sizeof id);
        adds(b, "{\""); adds(b, id); adds(b, "\"");
        ub += 2 + strlen(u->id) + 1;                       // past {"<id>"
    }
    add(b, ub, (size_t)(pb - ub));
    char tier[160];
    snprintf(tier, sizeof tier, "(\"doctrine_t%d\" cool(%d) d(%s) cost(%d))", t, cooldown, DOC_IDS[d], price);
    adds(b, tier);
    add(b, pe, (size_t)(ue - pe));
}

// one infantry purchase (its lines) put in doctrine d; less_pct: its squad_cost_factor that much lower (0: as in the game)
static void put_inf(Buf *b, const char *src, const DocInf *f, int d, int less_pct) {
    for (int k = 0; k < f->nlines; k++) {
        const char *lb = src + f->line_off[k], *le = lb + f->line_len[k];
        char name[96], from[96], to[128], doc[64];
        snprintf(from, sizeof from, "name(%s)", f->names[k]);
        const char *p = find(lb, le, from);
        if (!p || !field(lb, le, " d(", doc, sizeof doc)) continue;
        if (f->doctrine != d) { marked(f->names[k], d, f->tier, name, sizeof name); snprintf(to, sizeof to, "name(%s)", name); }
        else snprintf(to, sizeof to, "%s", from);
        add(b, lb, (size_t)(p - lb));
        adds(b, to);
        const char *q = p + strlen(from);
        const char *dp = find(q, le, " d(");
        if (!dp) continue;
        add(b, q, (size_t)(dp - q));
        adds(b, " d("); adds(b, DOC_IDS[d]); adds(b, ")");
        const char *r = dp + 3;
        while (r < le && *r != ')') r++;
        r++;
        const char *sp = less_pct ? find(r, le, " scf(") : NULL;
        if (sp) {                          // scf(0.85) -> scf(0.68): in hundredths, the same text on every machine
            const char *v = sp + 5, *ve = v;
            while (ve < le && *ve != ')') ve++;
            int whole = atoi(v), frac = 0;
            const char *dot = find(v, ve, ".");
            if (dot) { int dig = 0; for (const char *c = dot + 1; c < ve && dig < 2; c++, dig++) frac = frac * 10 + (*c - '0'); if (dig == 1) frac *= 10; }
            int h = (whole * 100 + frac) * (100 - less_pct) / 100;
            char nv[32];
            snprintf(nv, sizeof nv, " scf(%d.%02d)", h / 100, h % 100);
            add(b, r, (size_t)(sp - r));
            adds(b, nv);
            r = ve + 1;
        }
        add(b, r, (size_t)(le - r));
        adds(b, "\r\n");
    }
}

// The game's roster text (src, n) with every doctrine that has a design on rebuilt; malloc'd, NULL if none is on.
// Deterministic: the same game file and designs make the same bytes on every machine.
unsigned char *doc_build(const unsigned char *src_u, size_t n, size_t *out_n, char *what, size_t wcap, int army) {
    const char *src = (const char *)src_u;
    static DocUnit units[DOC_MAX_UNITS];
    static DocInf infs[DOC_MAX_INFS];
    static DocMp mps[DOC_MAX_MPS];
    int nu, ni, nm = 0;
    if (army < 0 || army >= DOC_ARMY_N || g_doc_ready <= 0 || !read_parts(src, n, army, units, &nu, infs, &ni) || !read_mps(src, n, army, mps, &nm)) return NULL;
    int u0 = g_doc_unit0[army], i0 = g_doc_inf0[army], m0 = g_doc_mp0[army];
    DocDesign des[DOCTRINE_N];
    AcquireSRWLockShared(&g_lock);
    memcpy(des, g_designs, sizeof des);
    ReleaseSRWLockShared(&g_lock);
    int any = 0;
    for (int d = 0; d < DOCTRINE_N; d++) if (DOC_ARMY[d] != army) des[d].on = 0;   // another army's roster
    for (int d = 0; d < DOCTRINE_N; d++) {
        if (!des[d].on) continue;
        DocScore sc;
        doc_score(&des[d], d, &sc);
        if (sc.bad) {                    // out of the rules (an edited ini): the game's doctrine
            rc_log("doctrine: %s breaks the constructor's rules (%d stars, bad %u): not used", DOC_IDS[d], sc.stars, sc.bad);
            des[d].on = 0;
        }
        for (int k = 0; k < DOC_MAX_DISC; k++)                  // a discount twice: once
            for (int j = 0; j < k; j++) if (des[d].disc[k] == des[d].disc[j]) des[d].disc[k] = -1;
        any |= des[d].on;
    }
    if (!any) return NULL;
    // the parts of this text by the constructor's indexes (the same file: the same order)
    if (nu != g_doc_nunit_a[army] || ni != g_doc_ninf_a[army] || nm != g_doc_nmp_a[army]) { rc_log("doctrine: the roster the game opens is not the one read at start"); return NULL; }
    // the purchases some custom doctrine has cheaper: hidden from players, a copy per doctrine
    int need[DOC_MAX_MPS] = {0}, cheap[DOCTRINE_N][DOC_MAX_MPS] = {{0}};
    for (int d = 0; d < DOCTRINE_N; d++)
        if (des[d].on)
            for (int k = 0; k < DOC_MAX_DISC; k++)
                if (des[d].disc[k] - m0 >= 0 && des[d].disc[k] - m0 < nm) { need[des[d].disc[k] - m0] = 1; cheap[d][des[d].disc[k] - m0] = 1; }
    char *drop = calloc(n + 1, 1);
    if (!drop) return NULL;
    for (int i = 0; i < nu; i++) if (des[units[i].doctrine].on) memset(drop + units[i].start, 1, (size_t)(units[i].end - units[i].start));
    for (int i = 0; i < ni; i++)
        if (des[infs[i].doctrine].on)
            for (int k = 0; k < infs[i].nlines; k++) {
                int a = infs[i].line_off[k], e = a + infs[i].line_len[k];
                while (e < (int)n && (src[e] == '\r' || src[e] == '\n')) e++;
                memset(drop + a, 1, (size_t)(e - a));
            }
    int first_unit = (int)n, first_inf = (int)n;
    for (int i = 0; i < nu; i++) if (units[i].start < first_unit) first_unit = units[i].start;
    for (int i = 0; i < ni; i++) if (infs[i].line_off[0] < first_inf) first_inf = infs[i].line_off[0];
    Buf b = {0};
    what[0] = 0;
    for (size_t i = 0; i <= n; i++) {
        if ((int)i == first_unit)
            for (int d = 0; d < DOCTRINE_N; d++) {
                if (!des[d].on) continue;
                adds(&b, "; // custom "); adds(&b, DOC_IDS[d]); adds(&b, "\r\n");
                DocScore sc;
                doc_score(&des[d], d, &sc);
                for (int t = 0; t < 3; t++)
                    for (int s = 0; s < 3; s++)
                        if (des[d].unit[t][s] - u0 >= 0 && des[d].unit[t][s] - u0 < nu) put_unit(&b, src, &units[des[d].unit[t][s] - u0], d, t + 1, sc.cost[t][s], sc.cool[t][s]);
                adds(&b, "\r\n");
                size_t w = strlen(what);
                snprintf(what + w, wcap - w, "%s%s", w ? ", " : "", DOC_IDS[d] + 5);
            }
        if ((int)i == first_inf)
            for (int d = 0; d < DOCTRINE_N; d++) {
                if (!des[d].on) continue;
                adds(&b, "; // custom "); adds(&b, DOC_IDS[d]); adds(&b, " infantry\r\n");
                for (int k = 0; k < DOC_MAX_INF_SLOTS; k++)
                    if (des[d].inf[k] - i0 >= 0 && des[d].inf[k] - i0 < ni) put_inf(&b, src, &infs[des[d].inf[k] - i0], d, 0);
            }
        for (int m = 0; m < nm; m++) {
            if (!need[m]) continue;
            if ((int)i == mps[m].close) adds(&b, "\t{not_for_player_sale 1}\r\n");
            if ((int)i == mps[m].end)
                for (int d = 0; d < DOCTRINE_N; d++)
                    if (DOC_ARMY[d] == army) put_mp_copy(&b, &mps[m], d, cheap[d][m] ? doc_mp_price(m0 + m) : mps[m].cost);
        }
        if (i < n && !drop[i]) add(&b, src + i, 1);
    }
    free(drop);
    if (b.bad) { free(b.p); return NULL; }
    *out_n = b.n;
    return (unsigned char *)b.p;
}

// a picture of the game's (resource/interface/scene.pak), for the constructor's cards
unsigned char *doc_scene_file(const char *name, size_t *n) { return game_file("resource\\interface\\scene.pak", name, n); }
