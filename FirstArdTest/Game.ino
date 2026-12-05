#include <avr/pgmspace.h>

#define GAME_MAX_ENEMIES 3
#define GAME_SKILL_SLOTS 6
#define GAME_MAP_ROWS 8
#define GAME_LIST_ROWS 6

// battle phases
#define BP_INTRO 0
#define BP_MENU 1
#define BP_ATTACK 2
#define BP_ITEM 3
#define BP_CHECK 4
#define BP_ACT 5
#define BP_ENEMY 6
#define BP_END 7

// last action taken, drawn in the log box
#define LOG_NONE 0
#define LOG_HIT 1
#define LOG_GUARD 2
#define LOG_HEAL 3
#define LOG_COOL 4
#define LOG_NOITEM 5
#define LOG_FOEHIT 6

// skill kinds
#define SK_PHYS 0
#define SK_MAGIC 1
#define SK_GUARD 2

struct Stats {
  uint8_t hp;
  uint8_t hpMax;
  uint8_t atk;
  uint8_t def;
  uint8_t spatk;
  uint8_t spdef;
  uint8_t spd;
};

struct SkillDef {
  const char *name;
  uint8_t kind;
  uint8_t power;
  uint8_t cd;
};

struct EnemyDef {
  const char *name;
  uint8_t hp;
  uint8_t atk;
  uint8_t def;
  uint8_t spatk;
  uint8_t spdef;
  uint8_t spd;
};

struct MapNode {
  uint8_t type;  // 0 fight, 1 loot, 2 boss, 255 empty
  uint8_t skip;  // rows to advance
  uint8_t mask;  // slots open in the next row
  uint8_t enc;
};

static const char S_BASIC[] PROGMEM = "Basic Attack";
static const char S_HEAVY[] PROGMEM = "Heavy Swing";
static const char S_FIRE[] PROGMEM = "Fireball";
static const char S_ICE[] PROGMEM = "Ice Shard";
static const char S_JAB[] PROGMEM = "Quick Jab";
static const char S_GUARD[] PROGMEM = "Guard";

static const char E_GOBLIN[] PROGMEM = "Goblin";
static const char E_RAT[] PROGMEM = "Giant Rat";
static const char E_SLIME[] PROGMEM = "Slime";
static const char E_WARDEN[] PROGMEM = "Warden";

// power is in tenths: 10 lands for half ATK on physical, full SPATK on magic
static const SkillDef SKILLS[] PROGMEM = {
  { S_BASIC, SK_PHYS, 10, 0 },
  { S_HEAVY, SK_PHYS, 16, 2 },
  { S_FIRE, SK_MAGIC, 12, 2 },
  { S_ICE, SK_MAGIC, 9, 1 },
  { S_JAB, SK_PHYS, 7, 0 },
  { S_GUARD, SK_GUARD, 0, 0 },
};

static const EnemyDef FOES[] PROGMEM = {
  { E_GOBLIN, 14, 10, 4, 4, 3, 5 },
  { E_RAT, 10, 8, 2, 2, 2, 7 },
  { E_SLIME, 18, 9, 6, 5, 5, 3 },
  { E_WARDEN, 34, 13, 7, 8, 6, 6 },
};

static const MapNode MAP_NODES[GAME_MAP_ROWS][2] PROGMEM = {
  { { 0, 1, 3, 0 }, { 255, 0, 0, 0 } },
  { { 0, 1, 3, 1 }, { 0, 1, 3, 2 } },
  { { 0, 1, 3, 1 }, { 255, 0, 0, 0 } },
  { { 0, 1, 3, 0 }, { 0, 2, 3, 2 } },
  { { 0, 1, 3, 1 }, { 255, 0, 0, 0 } },
  { { 0, 1, 3, 0 }, { 0, 1, 3, 1 } },
  { { 0, 1, 3, 2 }, { 255, 0, 0, 0 } },
  { { 2, 1, 0, 3 }, { 255, 0, 0, 0 } },
};

static Stats player;
static Stats foe[GAME_MAX_ENEMIES];
static uint8_t foeCount = 1;
static uint8_t foeTarget = 0;
static uint8_t foeEnc = 0;

static uint8_t skillSlots[GAME_SKILL_SLOTS];
static uint8_t skillCd[GAME_SKILL_SLOTS];
static uint8_t skillCount = 0;
static uint8_t potionCount = 0;

static uint8_t runRow = 0;
static uint8_t runMask = 1;
static uint8_t mapSel = 0;
static uint8_t mapSlotA = 0;
static uint8_t mapSlotB = 255;
static bool mapConfirm = false;
static uint8_t nextRow = 1;
static uint8_t nextMask = 3;
static uint8_t gold = 0;
static uint8_t kills = 0;

static uint8_t battlePhase = BP_INTRO;
static uint8_t battleSel = 0;
static uint8_t listTop = 0;
static uint8_t listNote = 0;
static uint8_t logCode = LOG_NONE;
static uint8_t logVal = 0;
static uint8_t logVal2 = 0;
static bool guarding = false;
static bool battleWon = false;

void gameNameN(const char *s, uint8_t n) {
  while (n--) {
    char c = pgm_read_byte(s);
    if (!c) return;
    display.write(c);
    s++;
  }
}

void gameHpText(uint8_t cur, uint8_t max, uint8_t y) {
  uint8_t len = 3 + (cur > 9) + (max > 9);
  display.setCursor(128 - len * 6, y);
  display.print(cur);
  display.print('/');
  display.print(max);
}

void gameBar(uint8_t cur, uint8_t max, uint8_t y) {
  display.drawRect(0, y, 128, 7, WHITE);
  if (!max) return;
  uint16_t w = (uint16_t)cur * 122 / max;
  if (w) display.fillRect(2, y + 2, (uint8_t)w, 3, WHITE);
}

void gameCell(uint8_t x, uint8_t y, bool sel, const __FlashStringHelper *label) {
  display.setCursor(x, y);
  display.print(sel ? F(">") : F(" "));
  display.print(label);
}

void gameStatPair(uint8_t y, const __FlashStringHelper *label, uint8_t a, uint8_t b) {
  display.setCursor(0, y);
  display.print(label);
  display.setCursor(40, y);
  display.print(a);
  display.setCursor(78, y);
  display.print(b);
}

uint8_t gameHit(uint8_t atkVal, uint8_t power, uint8_t mitVal, uint8_t div) {
  uint16_t raw = ((uint16_t)atkVal * power) / div;
  uint8_t cut = mitVal / 2;
  if (raw <= cut) return 1;
  return (uint8_t)(raw - cut);
}

uint8_t gameSlotSkill(uint8_t i) {
  if (i == 0) return 0;
  return skillSlots[i - 1];
}

uint8_t gamePreview(uint8_t idx) {
  SkillDef sk;
  memcpy_P(&sk, &SKILLS[idx], sizeof(SkillDef));
  if (sk.kind == SK_GUARD) return 0;
  if (sk.kind == SK_MAGIC) return gameHit(player.spatk, sk.power, foe[foeTarget].spdef, 10);
  return gameHit(player.atk, sk.power, foe[foeTarget].def, 20);
}

bool gameFoesDown() {
  for (uint8_t i = 0; i < foeCount; i++) {
    if (foe[i].hp) return false;
  }
  return true;
}

void gameTickCooldowns() {
  for (uint8_t i = 0; i < GAME_SKILL_SLOTS; i++) {
    if (skillCd[i]) skillCd[i]--;
  }
}

void gameUseSkill(uint8_t slot) {
  uint8_t idx = (slot == 255) ? 0 : skillSlots[slot];
  SkillDef sk;
  memcpy_P(&sk, &SKILLS[idx], sizeof(SkillDef));
  logVal2 = idx;

  if (sk.kind == SK_GUARD) {
    guarding = true;
    logCode = LOG_GUARD;
    battlePhase = BP_ACT;
    return;
  }

  uint8_t dmg;
  if (sk.kind == SK_MAGIC) dmg = gameHit(player.spatk, sk.power, foe[foeTarget].spdef, 10);
  else dmg = gameHit(player.atk, sk.power, foe[foeTarget].def, 20);

  if (foe[foeTarget].hp <= dmg) foe[foeTarget].hp = 0;
  else foe[foeTarget].hp -= dmg;

  logCode = LOG_HIT;
  logVal = dmg;
  if (slot != 255 && sk.cd) skillCd[slot] = sk.cd + 1;
  battlePhase = BP_ACT;
}

void gameUseItem() {
  potionCount--;
  uint8_t heal = 8;
  player.hp += heal;
  if (player.hp > player.hpMax) player.hp = player.hpMax;
  logCode = LOG_HEAL;
  logVal = heal;
  battlePhase = BP_ACT;
}

void gameEnemyTurn() {
  uint8_t total = 0;
  for (uint8_t i = 0; i < foeCount; i++) {
    if (!foe[i].hp) continue;
    uint8_t dmg = gameHit(foe[i].atk, 10, player.def, 20);
    if (guarding) {
      dmg /= 2;
      if (!dmg) dmg = 1;
    }
    if (player.hp <= dmg) player.hp = 0;
    else player.hp -= dmg;
    total += dmg;
  }
  guarding = false;
  logCode = LOG_FOEHIT;
  logVal = total;
  battlePhase = BP_ENEMY;
}

void gameStartBattle(uint8_t enc) {
  EnemyDef ed;
  memcpy_P(&ed, &FOES[enc], sizeof(EnemyDef));
  foeEnc = enc;
  foeCount = 1;
  foeTarget = 0;
  foe[0].hpMax = ed.hp;
  foe[0].hp = ed.hp;
  foe[0].atk = ed.atk;
  foe[0].def = ed.def;
  foe[0].spatk = ed.spatk;
  foe[0].spdef = ed.spdef;
  foe[0].spd = ed.spd;
  guarding = false;
  battleWon = false;
  logCode = LOG_NONE;
  battleSel = 0;
  listTop = 0;
  listNote = 0;
  battlePhase = BP_INTRO;
}

void gameLoadRow() {
  MapNode a, b;
  memcpy_P(&a, &MAP_NODES[runRow][0], sizeof(MapNode));
  memcpy_P(&b, &MAP_NODES[runRow][1], sizeof(MapNode));
  mapSlotA = 255;
  mapSlotB = 255;
  if (a.type != 255 && (runMask & 1)) mapSlotA = 0;
  if (b.type != 255 && (runMask & 2)) {
    if (mapSlotA == 255) mapSlotA = 1;
    else mapSlotB = 1;
  }
  mapSel = 0;
  mapConfirm = false;
}

void gameInitRun() {
  player.hpMax = 30;
  player.hp = 30;
  player.atk = 10;
  player.def = 6;
  player.spatk = 9;
  player.spdef = 5;
  player.spd = 6;

  for (uint8_t i = 0; i < GAME_SKILL_SLOTS; i++) {
    skillSlots[i] = 255;
    skillCd[i] = 0;
  }
  skillSlots[0] = 1;
  skillSlots[1] = 2;
  skillSlots[2] = 3;
  skillSlots[3] = 4;
  skillSlots[4] = 5;
  skillCount = 5;

  potionCount = 1;
  gold = 0;
  kills = 0;
  runRow = 0;
  runMask = 1;
  gameLoadRow();
}

void gameDrawLog() {
  switch (logCode) {
    case LOG_HIT:
      display.setCursor(0, 48);
      gameNameN((const char *)pgm_read_ptr(&SKILLS[logVal2].name), 15);
      display.print(F(" hit"));
      display.setCursor(0, 56);
      display.print(logVal);
      display.print(F(" damage"));
      break;
    case LOG_FOEHIT:
      display.setCursor(0, 48);
      gameNameN((const char *)pgm_read_ptr(&FOES[foeEnc].name), 15);
      display.print(F(" hits"));
      display.setCursor(0, 56);
      display.print(logVal);
      display.print(F(" damage"));
      break;
    case LOG_GUARD:
      display.setCursor(0, 48);
      display.print(F("Guard raised"));
      display.setCursor(0, 56);
      display.print(F("next hit halved"));
      break;
    case LOG_HEAL:
      display.setCursor(0, 48);
      display.print(F("Potion"));
      display.setCursor(0, 56);
      display.print(F("+"));
      display.print(logVal);
      display.print(F(" HP"));
      break;
    default:
      break;
  }
}

void gameDrawFrame() {
  display.setCursor(0, 0);
  gameNameN((const char *)pgm_read_ptr(&FOES[foeEnc].name), 12);
  gameHpText(foe[foeTarget].hp, foe[foeTarget].hpMax, 0);
  gameBar(foe[foeTarget].hp, foe[foeTarget].hpMax, 8);

  display.setCursor(0, 24);
  display.print(F("YOU"));
  gameHpText(player.hp, player.hpMax, 24);
  gameBar(player.hp, player.hpMax, 32);

  display.drawFastHLine(0, 44, 128, WHITE);
}

void gameDrawSkillList() {
  display.setCursor(0, 0);
  display.print(F("ATTACKS"));
  display.setCursor(98, 0);
  display.print(F("Y:use"));

  uint8_t count = skillCount + 1;
  if (battleSel < listTop) listTop = battleSel;
  if (battleSel >= listTop + GAME_LIST_ROWS) listTop = battleSel - GAME_LIST_ROWS + 1;

  for (uint8_t r = 0; r < GAME_LIST_ROWS; r++) {
    uint8_t i = listTop + r;
    if (i >= count) break;
    uint8_t y = 8 + r * 8;
    uint8_t idx = gameSlotSkill(i);
    display.setCursor(0, y);
    display.print(i == battleSel ? F(">") : F(" "));
    gameNameN((const char *)pgm_read_ptr(&SKILLS[idx].name), 15);
    if (i == 0) {
      display.setCursor(116, y);
      display.print(gamePreview(idx));
    } else if (skillCd[i - 1]) {
      display.setCursor(110, y);
      display.print(F("CD"));
      display.print(skillCd[i - 1]);
    } else {
      uint8_t pv = gamePreview(idx);
      if (pv) {
        display.setCursor(pv > 9 ? 116 : 122, y);
        display.print(pv);
      } else {
        display.setCursor(116, y);
        display.print(F("--"));
      }
    }
  }

  display.setCursor(0, 56);
  if (listNote == 1) display.print(F("still cooling"));
  else display.print(F("U/D Y:use C:back"));
}

void gameDrawItemList() {
  display.setCursor(0, 0);
  display.print(F("ITEMS"));
  display.setCursor(98, 0);
  display.print(F("Y:use"));

  display.setCursor(0, 8);
  display.print(F(">"));
  if (potionCount) {
    display.print(F("Potion x"));
    display.print(potionCount);
    display.setCursor(116, 8);
    display.print(F("+8"));
  } else {
    display.print(F("---- empty"));
  }

  display.setCursor(0, 56);
  if (listNote == 2) display.print(F("none left"));
  else display.print(F("Y:use C:back"));
}

void gameDrawCheck() {
  display.setCursor(40, 0);
  display.print(F("YOU"));
  display.setCursor(78, 0);
  display.print(F("ENEMY"));

  gameStatPair(8, F("HP"), player.hp, foe[foeTarget].hp);
  gameStatPair(16, F("ATK"), player.atk, foe[foeTarget].atk);
  gameStatPair(24, F("DEF"), player.def, foe[foeTarget].def);
  gameStatPair(32, F("SPATK"), player.spatk, foe[foeTarget].spatk);
  gameStatPair(40, F("SPDEF"), player.spdef, foe[foeTarget].spdef);
  gameStatPair(48, F("SPD"), player.spd, foe[foeTarget].spd);

  display.setCursor(0, 56);
  display.print(F("any button: back"));
}

void gameDrawBattle() {
  display.setTextSize(1);
  display.setTextColor(WHITE);

  if (battlePhase == BP_ATTACK) {
    gameDrawSkillList();
    return;
  }
  if (battlePhase == BP_ITEM) {
    gameDrawItemList();
    return;
  }
  if (battlePhase == BP_CHECK) {
    gameDrawCheck();
    return;
  }

  gameDrawFrame();

  if (battlePhase == BP_INTRO) {
    display.setCursor(0, 48);
    display.print(F("A foe appears"));
    display.setCursor(0, 56);
    display.print(F("Y: fight"));
  } else if (battlePhase == BP_MENU) {
    gameCell(0, 48, battleSel == 0, F("Attack"));
    gameCell(54, 48, battleSel == 1, F("Items"));
    gameCell(0, 56, battleSel == 2, F("Check"));
    gameCell(54, 56, battleSel == 3, F("----"));
  } else if (battlePhase == BP_END) {
    display.setCursor(0, 48);
    display.print(battleWon ? F("VICTORY") : F("DEFEATED"));
    display.setCursor(0, 56);
    display.print(F("Y: continue"));
  } else {
    gameDrawLog();
  }
}

void gameBattleInput(uint8_t btn) {
  if (battlePhase == BP_INTRO) {
    if (btn != BTN_YES) return;
    if (foe[foeTarget].spd > player.spd) gameEnemyTurn();
    else battlePhase = BP_MENU;
    return;
  }

  if (battlePhase == BP_MENU) {
    if (btn == BTN_UP_LEFT) {
      battleSel = battleSel ? battleSel - 1 : 3;
    } else if (btn == BTN_DOWN_RIGHT) {
      battleSel = (battleSel + 1) & 3;
    } else if (btn == BTN_YES) {
      if (battleSel == 0) {
        battlePhase = BP_ATTACK;
        battleSel = 0;
        listTop = 0;
        listNote = 0;
      } else if (battleSel == 1) {
        battlePhase = BP_ITEM;
        listNote = 0;
      } else if (battleSel == 2) {
        battlePhase = BP_CHECK;
      }
    }
    return;
  }

  if (battlePhase == BP_ATTACK) {
    uint8_t count = skillCount + 1;
    if (btn == BTN_CANCEL) {
      battlePhase = BP_MENU;
      battleSel = 0;
      listNote = 0;
      return;
    }
    if (btn == BTN_UP_LEFT) {
      battleSel = battleSel ? battleSel - 1 : count - 1;
      listNote = 0;
      return;
    }
    if (btn == BTN_DOWN_RIGHT) {
      battleSel = (battleSel + 1) % count;
      listNote = 0;
      return;
    }
    if (btn == BTN_YES) {
      if (battleSel && skillCd[battleSel - 1]) {
        listNote = 1;
        return;
      }
      gameUseSkill(battleSel ? battleSel - 1 : 255);
    }
    return;
  }

  if (battlePhase == BP_ITEM) {
    if (btn == BTN_CANCEL) {
      battlePhase = BP_MENU;
      battleSel = 0;
      listNote = 0;
      return;
    }
    if (btn == BTN_YES) {
      if (!potionCount) {
        listNote = 2;
        return;
      }
      gameUseItem();
    }
    return;
  }

  if (battlePhase == BP_CHECK) {
    battlePhase = BP_MENU;
    battleSel = 0;
    return;
  }

  if (battlePhase == BP_ACT) {
    if (btn != BTN_YES) return;
    if (gameFoesDown()) {
      battleWon = true;
      battlePhase = BP_END;
      return;
    }
    gameTickCooldowns();
    gameEnemyTurn();
    return;
  }

  if (battlePhase == BP_ENEMY) {
    if (btn != BTN_YES) return;
    if (!player.hp) {
      battleWon = false;
      battlePhase = BP_END;
      return;
    }
    battleSel = 0;
    battlePhase = BP_MENU;
    return;
  }

  if (battlePhase == BP_END) {
    if (btn != BTN_YES) return;
    if (!battleWon) {
      currentState = STATE_GAME_OVER;
      return;
    }
    kills++;
    gold += 10;
    if (nextRow >= GAME_MAP_ROWS) {
      currentState = STATE_GAME_WIN;
      return;
    }
    runRow = nextRow;
    runMask = nextMask;
    gameLoadRow();
    currentState = STATE_GAME_MAP;
  }
}

void gameDrawMap() {
  display.setTextSize(1);
  display.setTextColor(WHITE);

  display.setCursor(0, 0);
  display.print(F("MAP "));
  display.print(runRow + 1);
  display.print(F("/8"));
  gameHpText(player.hp, player.hpMax, 0);

  display.setCursor(0, 8);
  display.print(F("Gold "));
  display.print(gold);

  if (mapConfirm) {
    display.setCursor(0, 40);
    display.print(F("Abandon the run?"));
    display.setCursor(0, 56);
    display.print(F("Y:yes C:no"));
    return;
  }

  for (uint8_t i = 0; i < 2; i++) {
    uint8_t slot = i ? mapSlotB : mapSlotA;
    if (slot == 255) continue;
    MapNode n;
    memcpy_P(&n, &MAP_NODES[runRow][slot], sizeof(MapNode));
    uint8_t y = 24 + i * 8;
    display.setCursor(0, y);
    display.print(mapSel == i ? F(">") : F(" "));
    display.print(n.type == 2 ? F("BOSS ") : F("FIGHT "));
    gameNameN((const char *)pgm_read_ptr(&FOES[n.enc].name), 12);
  }

  display.setCursor(0, 56);
  display.print(F("U/D Y:go C:quit"));
}

void gameMapInput(uint8_t btn) {
  if (mapConfirm) {
    if (btn == BTN_YES) currentState = STATE_MENU;
    else if (btn == BTN_CANCEL) mapConfirm = false;
    return;
  }
  if (btn == BTN_CANCEL) {
    mapConfirm = true;
    return;
  }
  if (btn == BTN_UP_LEFT) {
    mapSel = 0;
    return;
  }
  if (btn == BTN_DOWN_RIGHT) {
    if (mapSlotB != 255) mapSel = 1;
    return;
  }
  if (btn == BTN_YES) {
    uint8_t slot = mapSel ? mapSlotB : mapSlotA;
    if (slot == 255) return;
    MapNode n;
    memcpy_P(&n, &MAP_NODES[runRow][slot], sizeof(MapNode));
    nextRow = runRow + n.skip;
    nextMask = n.mask;
    gameStartBattle(n.enc);
    currentState = STATE_GAME_BATTLE;
  }
}

void gameDrawOver() {
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(F("DEFEATED"));
  display.setCursor(0, 24);
  display.print(F("Row "));
  display.print(runRow + 1);
  display.print(F("/8"));
  display.setCursor(0, 32);
  display.print(F("Kills "));
  display.print(kills);
  display.setCursor(0, 40);
  display.print(F("Gold "));
  display.print(gold);
  display.setCursor(0, 56);
  display.print(F("Y: menu"));
}

void gameDrawWin() {
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(F("ACT CLEARED"));
  display.setCursor(0, 24);
  display.print(F("Gold "));
  display.print(gold);
  display.setCursor(0, 32);
  display.print(F("Kills "));
  display.print(kills);
  display.setCursor(0, 56);
  display.print(F("Y: menu"));
}
