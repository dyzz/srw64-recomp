/* The achievement list (tools/achievements/srw64-recomp.json) loaded with the SDK's rcheevos, and a few scenes
 * played on fake RDRAM in console byte order (tests/test_achievements.py checks what fires). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rc_runtime.h"
#include "cJSON.h"

static uint8_t ram[0x800000];
static int fired[256];
static const char* titles[256];

static void w8(uint32_t a, uint8_t v) { ram[a] = v; }
static void w16(uint32_t a, uint16_t v) { ram[a] = v >> 8; ram[a + 1] = v & 0xFF; }
static void w32(uint32_t a, uint32_t v) { w16(a, v >> 16); w16(a + 2, v & 0xFFFF); }
static uint16_t r16(uint32_t a) { return (uint16_t)(ram[a] << 8 | ram[a + 1]); }
static void setvar(unsigned n, unsigned v) {   /* the host's formula: BE halfword, bits 2*(n%8) */
  uint32_t at = 0x15E818 + (n / 8) * 2; unsigned s = 2 * (n % 8);
  w16(at, (uint16_t)((r16(at) & ~(3u << s)) | (v << s)));
}
static uint32_t peek(uint32_t a, uint8_t* b, uint32_t n, void* ud) {
  (void)ud; if (a + n > sizeof ram) return 0; memcpy(b, ram + a, n); return n;
}
static int32_t board_value = -1;
static void on_event(const rc_runtime_event_t* e) {
  if (e->type == RC_RUNTIME_EVENT_ACHIEVEMENT_TRIGGERED) fired[e->id] = 1;
  if (e->type == RC_RUNTIME_EVENT_LBOARD_TRIGGERED) board_value = e->value;
}
static rc_runtime_t rt;
static void frame(void) { rc_runtime_do_frame(&rt, on_event, peek, NULL, NULL); }
static void report(const char* scene) {
  printf("%s:", scene);
  for (int i = 0; i < 256; i++) if (fired[i]) { printf(" [%d %s]", i, titles[i]); fired[i] = 0; }
  if (board_value >= 0) { printf(" {board %d}", board_value); board_value = -1; }
  printf("\n");
}
static void clear_stage(uint8_t scene) {
  w8(0x15DA02, 3); frame(); frame();
  w8(0x10F5F1, scene); w8(0x10F5EF, ram[0x10F5EF] + 1); w16(0x10F5EC, r16(0x10F5EC) + 7);
  w8(0x15DA02, 0x24); frame(); frame();
  w8(0x15DA02, 4); frame();
}

int main(int argc, char** argv) {
  FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
  char* text = malloc(n + 1); fread(text, 1, n, f); text[n] = 0; fclose(f);
  cJSON* root = cJSON_Parse(text);
  rc_runtime_init(&rt);
  int ok = 0, total = 0;
  cJSON* a;
  cJSON_ArrayForEach(a, cJSON_GetObjectItem(root, "achievements")) {
    int id = cJSON_GetObjectItem(a, "id")->valueint;
    titles[id] = cJSON_GetObjectItem(a, "title")->valuestring;
    if (!cJSON_GetObjectItem(a, "trigger")) continue;   /* the host's events (achievement_kills.hpp) */
    int r = rc_runtime_activate_achievement(&rt, id, cJSON_GetObjectItem(a, "trigger")->valuestring, NULL, 0);
    total++; if (r == RC_OK) ok++; else printf("BAD %d %s: %s\n", id, titles[id], rc_error_str(r));
  }
  cJSON* b = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "leaderboards"), 0);
  int lr = rc_runtime_activate_lboard(&rt, 1, cJSON_GetObjectItem(b, "mem")->valuestring, NULL, 0);
  int pr = rc_runtime_activate_richpresence(&rt, cJSON_GetObjectItem(root, "rich_presence")->valuestring, NULL, 0);
  printf("achievements %d/%d, leaderboard %s, rich presence %s\n", ok, total, rc_error_str(lr), rc_error_str(pr));

  /* Boot: nothing set. */
  for (int i = 0; i < 5; i++) frame();
  report("boot");
  /* Title screen, then a new game as Ark. */
  w8(0x15DA02, 7); frame(); report("title");
  memset(ram + 0x15E818, 0xFF, 0x34);   /* 800A4790: all variables 3 */
  w16(0x1602EE, 0x3DD1); w8(0x15DA02, 3); frame(); report("new game (Ark)");
  clear_stage(2); report("clear stage 1 (S2)");
  w8(0x15E990 + 2 * 3, 1);             /* Psycoframe dropped */
  for (int s = 0; s < 4; s++) clear_stage(10 + s);
  clear_stage(14); report("clear S14 with the Psycoframe");
  setvar(10, 1); clear_stage(30); report("Daybreak, OZ");
  /* Ehrlich joins in the end events of S123 (mode 0x24). */
  w8(0x15DA02, 3); frame(); frame();
  w8(0x10F5F1, 123); w8(0x15DA02, 0x24); frame();
  w8(0x172F40 + 57 * 0x4C, 1); w16(0x172F40 + 57 * 0x4C + 2, 29); frame(); report("S123 end, Ehrlich");
  w8(0x15DA02, 4); frame();
  /* A pilot reaches 100 kills; two Haros. */
  w8(0x172F40 + 3 * 0x4C, 1); w16(0x172F40 + 3 * 0x4C + 2, 36); w16(0x172F40 + 3 * 0x4C + 0x14, 99); frame(); report("99 kills");
  w16(0x172F40 + 3 * 0x4C + 0x14, 100); w8(0x15E990 + 4, 2); frame(); report("100 kills, 2 Haros");
  /* Minerva X in unit slot 139. */
  w8(0x16A210 + 139 * 0x54, 1); w16(0x16A210 + 139 * 0x54 + 2, 264); frame(); report("Minerva X");
  /* Demo battle on the title: guarded. */
  w8(0x15DA02, 28); w8(0x15E990 + 28, 1); frame(); report("title demo battle with New Z (guarded)");
  w8(0x15DA02, 4); frame(); report("intermission with New Z");
  /* Final stage. */
  clear_stage(105); clear_stage(106); report("final stage (OZ)");
  /* Rich presence. */
  char buf[256];
  w8(0x10F5F0, 107);
  rc_runtime_get_richpresence(&rt, buf, sizeof buf, peek, NULL, NULL); printf("presence: %s\n", buf);

  /* A second run: Complete Pacifism, var bits for var11 = 1 and var10 = 0. */
  rc_runtime_reset(&rt);
  memset(ram, 0, sizeof ram); frame();
  memset(ram + 0x15E818, 0xFF, 0x34); w16(0x1602EE, 0x3DD4); setvar(10, 0); setvar(11, 1); w8(0x10F5EF, 50);
  clear_stage(106); report("final stage (Manami, Complete Pacifism)");
  setvar(11, 0); w8(0x15DA02, 3); frame(); clear_stage(106); report("final stage again (Independence Army)");

  /* A third run: Brad. Kurtz is in the pilot table as an ally through the opening chapters
     (Windows, 2026-12-10), which must not count as recruiting him. */
  rc_runtime_reset(&rt);
  memset(ram, 0, sizeof ram); frame();
  w8(0x15DA02, 7); frame();
  memset(ram + 0x15E818, 0xFF, 0x34);
  w16(0x1602EE, 0x3DD3); w8(0x15DA02, 3);
  w8(0x172F40, 1); w16(0x172F40 + 2, 27);
  w8(0x172F40 + 0x4C, 1); w16(0x172F40 + 0x4C + 2, 31);
  frame(); report("new game (Brad), Kurtz in the table");
  for (int s = 4; s <= 9; s++) clear_stage(s);
  report("Brad's opening chapters");
  /* S124 ends: var21 is 1 with too few kills, 2 when Kurtz joins. */
  w8(0x15DA02, 3); frame(); frame();
  w8(0x10F5F1, 124); setvar(21, 1); w8(0x15DA02, 0x24); frame(); frame(); report("S124 end, too few kills");
  setvar(21, 2); frame(); report("S124 end, Kurtz joins");
  w8(0x15DA02, 4); frame();
  /* Rosamia is our pilot in S37 before she turns (var15 0 or 3); S41's persuasion writes 1. */
  w8(0x172F40 + 5 * 0x4C, 1); w16(0x172F40 + 5 * 0x4C + 2, 59); w8(0x15DA02, 3); setvar(15, 0); frame(); frame();
  report("S37, Rosamia in the table");
  setvar(15, 1); frame(); report("S41, Rosamia persuaded");
  /* Kyral is deployed on our side in S104 and joins if he lasts to the end. */
  w8(0x172F40 + 6 * 0x4C, 1); w16(0x172F40 + 6 * 0x4C + 2, 10); frame(); frame(); report("S104, Kyral deployed");
  clear_stage(104); report("S104 cleared with Kyral");

  /* A fourth run, as Ark: the second set (docs/design/achievements-design.md). */
  rc_runtime_reset(&rt);
  memset(ram, 0, sizeof ram); frame();
  w8(0x15DA02, 7); frame();
  memset(ram + 0x15E818, 0xFF, 0x34);
  w16(0x1602EE, 0x3DD1); w8(0x15DA02, 3); frame();
#define UNIT(k) (0x16A210 + (k) * 0x54)
#define PILOT(k) (0x172F40 + (k) * 0x4C)
  /* Free records hold number 0xFFFF (800A4790's new game, and every removal). */
  for (int k = 0; k < 140; k++) w16(UNIT(k) + 2, 0xFFFF);
  for (int k = 0; k < 100; k++) w16(PILOT(k) + 2, 0xFFFF);
  frame();
  /* S14 ends; the records appear with the intermission. Two of the three, then all three. */
  w8(0x10F5F1, 14); w8(0x15DA02, 0x24); frame(); w8(0x15DA02, 4);
  w8(UNIT(0), 1); w16(UNIT(0) + 2, 55); w8(UNIT(1), 1); w16(UNIT(1) + 2, 54);
  frame(); report("S14 cleared, two of the three");
  w8(UNIT(2), 1); w16(UNIT(2) + 2, 58); frame(); report("S14 cleared, all three");
  /* Kills and levels. */
  w8(PILOT(0), 1); w16(PILOT(0) + 2, 25); w16(PILOT(0) + 0x14, 19); w8(PILOT(0) + 5, 59); frame(); report("19 kills, level 59");
  w16(PILOT(0) + 0x14, 20); w8(PILOT(0) + 5, 60); frame(); report("20 kills, level 60");
  /* Funds (u32). */
  ram[0x10F5F4] = 0x00; ram[0x10F5F5] = 0x2D; ram[0x10F5F6] = 0xC6; ram[0x10F5F7] = 0xBF; frame(); report("funds 2,999,999");
  ram[0x10F5F7] = 0xC0; frame(); report("funds 3,000,000");
  /* Upgrades: a limit of 7 with one stat at 6, then all at 7; then a limit of 15 at 15. */
  w8(UNIT(3), 1); w16(UNIT(3) + 2, 119); w8(UNIT(3) + 0x51, 7);
  for (int n = 0; n < 5; n++) w8(UNIT(3) + 0x4C + n, n == 4 ? 6 : 7);
  frame(); report("four stats at the limit");
  w8(UNIT(3) + 0x50, 7); frame(); report("five stats at the limit");
  for (int n = 0; n < 5; n++) w8(UNIT(0) + 0x4C + n, 15);
  w8(UNIT(0) + 0x51, 15); frame(); report("five stats at 15");
  /* Custom Gundams: one, then four with a freed record saying the fifth, then the fifth. */
  w16(UNIT(3) + 2, 121); frame(); report("Wing Zero Custom");
  w8(UNIT(4), 1); w16(UNIT(4) + 2, 116); w8(UNIT(5), 1); w16(UNIT(5) + 2, 125); w8(UNIT(6), 1); w16(UNIT(6) + 2, 129);
  frame(); report("four Customs");
  w8(UNIT(7), 1); w16(UNIT(7) + 2, 131); frame(); report("five Customs");
  /* Units by number. */
  w8(UNIT(8), 1); w16(UNIT(8) + 2, 2); w8(UNIT(9), 1); w16(UNIT(9) + 2, 79); w8(UNIT(10), 1); w16(UNIT(10) + 2, 323);
  frame(); report("God Gundam H, Neue Ziel, red Qubeley");
  /* Gato fights beside us in S49 and joins in its end events. */
  w8(PILOT(1), 1); w16(PILOT(1) + 2, 52); frame(); frame(); report("S49, Gato deployed");
  clear_stage(49); report("S49 cleared with Gato");
  /* Schwarz: var46 is 0 only after S137's end events. */
  w8(0x15DA02, 3); frame(); frame();
  w8(0x10F5F1, 137); w8(0x15DA02, 0x24); frame(); frame(); report("S137 end, Schwarz gone");
  setvar(46, 0); frame(); report("S137 end, Schwarz stays");
  w8(0x15DA02, 4); frame();
  /* GAME OVER on the map. */
  w8(0x15DA02, 3); w8(0x172EB0, 5); frame(); frame();
  w8(0x172EB0, 0x54); frame(); report("GAME OVER");
  w8(0x172EB0, 5); frame();
  /* Battles: the participant table (cell 0 attacker, cell 1 defender) is filled at the confirmation
     page (state 24 substate 1) and the rules wait for the map to enter 24/10 after the payout, which
     only a played battle reaches. The sequences are the real game's (build_list.py). */
#define CELL(c) (0x18B6E8 + (c) * 0x5C)
  const uint32_t ours = 0x80180000, theirs = 0x80180100, gun = 0x80180200, foe = 0x80180300;
  w16(theirs + 4 - 0x80000000, 5000); w32(theirs + 0x38 - 0x80000000, foe); w16(foe + 2 - 0x80000000, 40);
  w16(ours + 4 - 0x80000000, 9000);
#define BATTLE(sub) do { w8(0x172EB0, 24); w8(0x172EB2, sub); frame(); } while (0)
#define WINDOW() do { w8(0x172EB0, 80); w8(0x172EB2, 0); frame(); } while (0)
  /* Animations on: 24/4, 80, 24/5..7, 80, 24/10, 24/13. */
#define PLAYED() do { BATTLE(4); WINDOW(); BATTLE(5); BATTLE(7); WINDOW(); BATTLE(10); BATTLE(13); } while (0)
#define SET(atk, def, wpn, dmg, res) do { w16(CELL(0), atk == ours ? 0x42 : 0x61); w32(CELL(0) + 4, atk); \
    w16(CELL(1), def == ours ? 0x42 : 0x61); w32(CELL(1) + 4, def); w32(CELL(0) + 8, gun); w32(CELL(1) + 8, gun); \
    w16(gun + 2 - 0x80000000, wpn); w16(CELL(0) + 0x14, dmg); w16(CELL(1) + 0x14, 0); w8(CELL(1) + 0x26, res); \
    w8(CELL(0) + 0x26, 0x16); } while (0)
  /* The confirmation page settles a Love-Love Tenkyoken for 40,000 that kills, then the player cancels. */
  BATTLE(0); SET(ours, theirs, 1216, 40000, 0xFF); w16(theirs + 4 - 0x80000000, 0); BATTLE(1); report("Love-Love Tenkyoken settled, not played");
  w16(theirs + 4 - 0x80000000, 5000); w8(0x172EB0, 5); w8(0x172EB2, 0); frame();
  /* Played: a Shuffle Alliance Fist that misses, then one for 12,000 that leaves the enemy standing. */
  BATTLE(0); SET(ours, theirs, 1217, 0, 0x16); BATTLE(1); PLAYED(); report("Shuffle Alliance misses");
  BATTLE(0); SET(ours, theirs, 1217, 12000, 0xFF); BATTLE(1); PLAYED(); report("Shuffle Alliance hits");
  /* An enemy deals 40,000 to us: not ours. Then the Final Dynamic Special for 65,535 shoots one down. */
  BATTLE(0); SET(theirs, ours, 100, 40000, 0xFF); BATTLE(1); PLAYED(); report("an enemy deals 40,000");
  /* Animations off: the 0x4B chain counts its own substates to 9, never passing 24/9, then 80, 24/10. */
#define QUICK(sub) do { w8(0x172EB0, 0x4B); w8(0x172EB2, sub); frame(); } while (0)
  BATTLE(0); SET(ours, theirs, 1225, 65535, 0xFF); w16(theirs + 4 - 0x80000000, 0); BATTLE(1);
  QUICK(3); QUICK(6); QUICK(9); WINDOW(); BATTLE(10); BATTLE(13);
  report("Final Dynamic Special for 65,535");
  /* An enemy attacks and our counter with Tenryu Mametsujin shoots it down (cell 1 is ours). */
  w16(theirs + 4 - 0x80000000, 5000); BATTLE(0); SET(theirs, ours, 100, 3000, 0xFF);
  w16(CELL(1) + 0x14, 31000); w8(CELL(0) + 0x26, 0xFF); w16(gun + 2 - 0x80000000, 1219); w16(theirs + 4 - 0x80000000, 0);
  PLAYED(); report("countered with Tenryu Mametsujin");
  /* Master Asia in S29 (character status byte 0x15DE90 + 0x12: 1 on the map, 2 withdrawn, 0 shot down).
     He withdraws at 30%; in another run he is shot down, his unit record already cleared. */
  w8(0x10F5F1, 29); w8(0x15DE90 + 0x12, 1); frame();
  w8(0x15DE90 + 0x12, 2); frame(); report("Master Asia withdraws");
  w8(0x15DE90 + 0x12, 0xFF); frame(); w8(0x15DE90 + 0x12, 1); frame();
  w8(0x15DE90 + 0x12, 0); w16(foe + 2 - 0x80000000, 0xFFFF); frame(); report("Master Asia shot down");
  w8(0x172EB0, 5); w8(0x172EB2, 0); frame();
  clear_stage(106); report("final stage (Ark, second set)");
  return ok == total && lr == RC_OK && pr == RC_OK ? 0 : 1;
}
