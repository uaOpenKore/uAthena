#!/usr/bin/env python3
"""The random enchant pool (forum tid=254, decisions of S./Marky 2026-12-02) -> stone items 8000+.
Each bonus has 3 strengths: enchant cell 1 = low, cell 2 = mid, cells 3/4 = high.
Item kinds: W weapon, S shield, H headgear, A armor, G garment, F shoes, C accessory.
  ench_pool.py itemdb   -> item_db lines
  ench_pool.py table    -> the Russian table for S.
  ench_pool.py npc      -> the NPC's pool arrays (eAthena)"""
import sys
BASE = 8000
RACES = [("Formless", "RC_Formless", "Бесформенные"), ("Brute", "RC_Brute", "Звери"), ("Plant", "RC_Plant", "Растения"),
         ("Insect", "RC_Insect", "Насекомые"), ("Fish", "RC_Fish", "Рыбы"), ("Demon", "RC_Demon", "Демоны"),
         ("Undead", "RC_Undead", "Нежить"), ("Angel", "RC_Angel", "Ангелы"), ("Dragon", "RC_Dragon", "Драконы")]
SIZES = [("Small", "0", "Малые"), ("Medium", "1", "Средние"), ("Large", "2", "Большие")]
ELES = [("Fire", "Ele_Fire", "Огонь"), ("Water", "Ele_Water", "Вода"), ("Wind", "Ele_Wind", "Ветер"), ("Earth", "Ele_Earth", "Земля"),
        ("Holy", "Ele_Holy", "Святость"), ("Shadow", "Ele_Dark", "Тьма"), ("Ghost", "Ele_Ghost", "Призрак")]
STATUS = [("Stun", "Eff_Stun", "Оглушение"), ("Blind", "Eff_Blind", "Слепота"), ("Sleep", "Eff_Sleep", "Сон"),
          ("Silence", "Eff_Silence", "Молчание"), ("Stone", "Eff_Stone", "Окаменение")]
# key, EN label (with {v}), RU label, script (with {v}), values low/mid/high, kinds
P = []
def add(key, en, ru, sc, vals, kinds): P.append((key, en, ru, sc, vals, kinds))
for st, ru in (("STR", "STR"), ("DEX", "DEX"), ("INT", "INT")):
    add(st, st + " +{v}", ru + " +{v}", "bonus b%s,{v};" % st.capitalize(), (1, 1, 2), "WHC")
for st, ru in (("VIT", "VIT"), ("AGI", "AGI"), ("LUK", "LUK")):
    add(st, st + " +{v}", ru + " +{v}", "bonus b%s,{v};" % st.capitalize(), (1, 1, 2), "SAGFC")
add("ATKR", "ATK +{v}%", "ATK +{v}%", "bonus bAtkRate,{v};", (1, 1, 2), "WC")
add("MATKR", "MATK +{v}%", "MATK +{v}%", "bonus bMatkRate,{v};", (1, 1, 2), "WC")
add("ATK", "ATK +{v}", "ATK +{v}", "bonus bBaseAtk,{v};", (2, 6, 10), "WC")
add("HIT", "HIT +{v}", "Точность +{v}", "bonus bHit,{v};", (2, 3, 4), "WHFC")
add("CRI", "CRIT +{v}", "Крит +{v}", "bonus bCritical,{v};", (1, 2, 3), "WHFC")
add("CRID", "Critical damage +{v}%", "Крит. урон +{v}%", "bonus bCritAtkRate,{v};", (2, 3, 4), "WHC")
add("CAST", "Cast time -{v}%", "Время каста -{v}%", "bonus bCastrate,-{v};", (1, 1, 2), "WHC")
add("DELAY", "After-cast delay -{v}%", "Задержка после умения -{v}%", "bonus bDelayrate,-{v};", (1, 1, 2), "WHC")
add("ASPD", "Attack speed +{v}%", "Скорость атаки +{v}%", "bonus bAspdRate,{v};", (1, 1, 2), "WGC")
add("IGNDEF", "Ignores {v}% of DEF", "Игнор {v}% DEF", "bonus bIgnoreDefRate,{v};", (1, 2, 3), "FC")
add("IGNMDEF", "Ignores {v}% of MDEF", "Игнор {v}% MDEF", "bonus bIgnoreMdefRate,{v};", (1, 2, 3), "FC")
for en, c, ru in RACES:
    add("R" + en, "Damage to " + en + " +{v}%", "Урон по: " + ru + " +{v}%", "bonus2 bAddRace,%s,{v};" % c, (1, 2, 3), "WC")
for en, c, ru in SIZES:
    add("Z" + en, "Damage to " + en + " size +{v}%", "Урон по размеру: " + ru + " +{v}%", "bonus2 bAddSize,%s,{v};" % c, (1, 2, 3), "WC")
for en, c, ru in ELES:
    add("E" + en, "Damage to " + en + " element +{v}%", "Урон по стихии " + ru + " +{v}%", "bonus2 bAddEle,%s,{v};" % c, (1, 2, 3), "WC")
add("NONBOSS", "Damage to normal monsters +{v}%", "Урон по обычным монстрам +{v}%", "bonus2 bAddRace,RC_NonBoss,{v};", (1, 2, 3), "HFC")
add("HPR", "Max HP +{v}%", "Макс. HP +{v}%", "bonus bMaxHPrate,{v};", (1, 1, 2), "SA")
add("SPR", "Max SP +{v}%", "Макс. SP +{v}%", "bonus bMaxSPrate,{v};", (1, 1, 2), "SA")
add("HP", "Max HP +{v}", "Макс. HP +{v}", "bonus bMaxHP,{v};", (50, 150, 250), "C")
add("SP", "Max SP +{v}", "Макс. SP +{v}", "bonus bMaxSP,{v};", (10, 30, 50), "C")
add("DEF", "DEF +{v}", "DEF +{v}", "bonus bDef,{v};", (1, 1, 2), "SHAGFC")
add("MDEF", "MDEF +{v}", "MDEF +{v}", "bonus bMdef,{v};", (1, 1, 2), "SHAGFC")
for en, c, ru in RACES:
    add("SR" + en, "Damage from " + en + " -{v}%", "Урон от: " + ru + " -{v}%", "bonus2 bSubRace,%s,{v};" % c, (1, 2, 3), "SAG")
for en, c, ru in SIZES:
    add("SZ" + en, "Damage from " + en + " size -{v}%", "Урон от размера: " + ru + " -{v}%", "bonus2 bSubSize,%s,{v};" % c, (1, 2, 3), "SAG")
for en, c, ru in ELES:
    add("SE" + en, en + " resistance +{v}%", "Защита от стихии " + ru + " +{v}%", "bonus2 bSubEle,%s,{v};" % c, (1, 2, 3), "SAG")
for en, c, ru in STATUS:
    kinds = "AFC" if en == "Stone" else "SHGC"
    add("RS" + en, en + " resistance +{v}%", "Сопротивление: " + ru + " +{v}%", "bonus2 bResEff,%s,{v}00;" % c, (5, 7, 10), kinds)
add("HPREG", "HP recovery +{v}%", "Восстановление HP +{v}%", "bonus bHPrecovRate,{v};", (3, 6, 10), "GFC")
add("SPREG", "SP recovery +{v}%", "Восстановление SP +{v}%", "bonus bSPrecovRate,{v};", (3, 6, 10), "HFC")
add("HEAL", "Heal effect +{v}%", "Сила лечения +{v}%", "bonus bHealPower,{v};", (2, 3, 4), "SF")
add("POT", "Potion healing +{v}%", "Лечение от зелий +{v}%", "bonus2 bAddItemHealRate,IG_Potion,{v};", (2, 3, 4), "SF")
add("MOVE", "Move speed +{v}%", "Скорость бега +{v}%", "bonus bSpeedAddRate,{v};", (1, 2, 3), "FC")  # pre-re: speed is precious, 3 items x 3%

def stones():
    out = []
    for i, (key, en, ru, sc, vals, kinds) in enumerate(P):
        for t in range(3):
            out.append((BASE + i * 3 + t, key, t, en.format(v=vals[t]), ru.format(v=vals[t]), sc.format(v=vals[t]), kinds))
    return out

if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "table"
    S = stones()
    if cmd == "itemdb":
        for sid, key, t, en, ru, sc, kinds in S:
            disp = ("Ench " + en).replace(",", "")[:50]
            print("%d,Ench_%s%d,%s,6,20,,10,,,,,,,,0,,,,,{ %s },{},{}" % (sid, key, t + 1, disp, sc))
    elif cmd == "clientinfo":  # db/client_iteminfo.txt: what BornRok shows for the stones (0x7b00)
        print("// <id>TAB<name>TAB<description> -- items the content (GRF) does not know, sent to BornRok 0.0.172+ (0x7b00).")
        print("// The Enchanter's stones are generated by enchant/ench_pool.py (tests branch sqlaudit/lib/ench_pool.py).")
        names = {"W": "weapons", "S": "shields", "H": "headgear", "A": "armor", "G": "garments", "F": "shoes", "C": "accessories"}
        for sid, key, t, en, ru, sc, kinds in S:
            cell = ("cell 1", "cell 2", "cells 3 and 4")[t]
            print("%d\t%s\t^0000FF%s^000000\\nAn enchantment put into a hidden card cell by the Enchanter (%s strength).\\nFound on: %s." % (
                sid, ("Ench " + en).replace(",", "")[:50], en, cell, ", ".join(names[k] for k in kinds)))
    elif cmd == "npc":
        for k in "WSHAGFC":
            ids = [str(BASE + i * 3) for i, p in enumerate(P) if k in p[5]]
            print("setarray $@ench_%s[0],%s;" % (k, ",".join(ids)))
    else:
        names = {"W": "Оружие", "S": "Щит", "H": "Голова", "A": "Броня", "G": "Плащ", "F": "Обувь", "C": "Аксессуар"}
        print("%d бонусов × 3 уровня = %d камней (id %d–%d)" % (len(P), len(S), BASE, BASE + len(S) - 1))
        for k in "WSHAGFC":
            print("%s: %d бонусов" % (names[k], sum(1 for p in P if k in p[5])))
        for key, en, ru, sc, vals, kinds in P:
            print("%s — %s — %s" % (ru.format(v="/".join(str(v) for v in vals)), " ".join(names[k] for k in kinds), sc.split("{")[0].strip()))
