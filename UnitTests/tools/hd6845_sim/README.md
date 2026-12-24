# Simulation du CRTC 0 (HD6845S) au niveau transistor

Compare `CPCCoreEmu/CRTC_0.cpp` à la puce, simulée à partir de la netlist que
[hd6845-trace](https://github.com/waitingforvsync/hd6845-trace) extrait de photos du die.

- `hdsim.py` : le simulateur (`Chip`, `Silicon`) ;
- `crtc_trace.cpp`, `build.bat` : `CRTC_0.cpp` seul, sans le reste de la machine ;
- `compare.py` : le balayage des écritures de registres et le bilan par classe.

## Lancer

Python 3 avec `numpy` et `numba`, Visual Studio. La netlist n'est pas copiée ici : le dépôt d'origine n'a pas de licence.

```
git clone https://github.com/waitingforvsync/hd6845-trace
git -C hd6845-trace checkout 244ab835cae5e137585ec35ee94ed0608b0c10f1
set HD6845_NETLIST=%CD%\hd6845-trace\out\netlist.json
<CPCCore>\UnitTests\tools\hd6845_sim\build.bat
python <CPCCore>\UnitTests\tools\hd6845_sim\compare.py --show "R0=C0"
```

Autre commit de la netlist : les numéros de transistors de `AMB020` peuvent changer, le simulateur s'arrête alors.

## Limites

- **Le tracé n'est pas terminé.** Une divergence est un indice, pas une preuve : la confronter au Compendium, à SHAKER
  et à un vrai CPC avant de changer le code.
- **Contredit par de vrais CPC pour R0 écrit avec la valeur courante de C0** (2026-12-24). Dans la netlist, un seul verrou
  C0==R0, transparent quand CLK est bas, commande C0, C4 et C9 : C4 avance dès le caractère suivant. Sur les photos de
  SHAKER (A `#0081` à `#0085`, B `#01EA`, `#01EB`, `#01EE`, `#01EF`) et dans le Compendium 13.7.2, C4 utilise le test fait
  avant l'écriture, C0 la nouvelle valeur. `CRTC_0.cpp` suit les photos : les classes `R0=C0`, `R0=0 then 15` et
  `R0=1 then 15` diffèrent donc de la simulation, et c'est attendu. Ne pas « corriger » le code dans ce sens. Cause
  inconnue : instant réel de l'écriture, tracé (AMB-068), ou autre puce CRTC 0 (UM6845) sur le CPC des photos.
- **AMB-020** : la netlist publiée relie deux portes à `tc1_x1`, ce qui rend les trames irrégulières même avec R8=0.
  Le simulateur coupe cette liaison (`AMB020` dans `hdsim.py`). Ce choix ne joue que sur la VSYNC entrelacée.
- **Non décidable** : R3l=0 (la bascule HSYNC reçoit set et reset ensemble), VSYNC en R8=3 avec R9 impair (la liaison vers
  le bit 0 de R7 n'est pas tracée).
- **Phase** : `L` écrit pendant CLK bas, `H` pendant CLK haut. La correspondance avec `OUT (C),r8` et `OUTI` n'est pas calée.
