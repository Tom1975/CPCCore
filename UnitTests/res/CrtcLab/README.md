# CRTC LAB

Expérience CRTC de LambdaMikel et Claude (19 décembre 2026), https://github.com/lambdamikel/cpc-crtc-lab
(commit `a9b6fc7`). Six vrais CPC ont été mesurés et photographiés : quatre CPC 464 avec un CRTC 0, un CPC 464 récent avec
un CRTC 1 (UM6845R) et un CPC 664 avec un CRTC 2 (MC6845).

| Fichier | Contenu |
|---|---|
| `TEST.ROM` | ROM de test du lab (`rom/TEST.ROM`, 16 Ko), à mettre dans un slot de ROM 1 à 6 d'un CPC 464 |
| `LICENSE` | GPL-3.0, la licence du lab. Les sources de la ROM sont dans le dépôt du lab (`src/fieldrom.asm`, `tools/mkfield.sh`) |
| `reference/<cas>/*.png` | captures Sugarbox validées à la main contre les photos du lab (tableau plus bas) |

## L'effet

Sur un CRTC 0, avec R4 = R9 = 0 (chaque ligne est une trame d'une ligne, donc C4 = C9 = 0) et R6 = 0, image et border
alternent tous les 0,5 µs (§18.3.2 du compendium). Le lab a mesuré ce que le compendium ne dit pas : le SKEW de R8
(`#10`, `#20`) supprime toute l'alternance. R8 donne donc trois niveaux dans la ligne, au caractère près : image (`#10`),
moitié image et moitié border (`#00`), border (`#30`). Sugarbox le fait depuis la correction de `CRTC::ClockDispTmg`
(décembre 2026). Avant, il affichait le border à la place de l'image, comme AMSpiriT et ACE-DL.

Dans chaque caractère, le border vient en premier et l'octet affiché ensuite. Les couleurs des raies le montrent sur les
photos des CRTC 0 et 2 : cyan, vert et jaune dans la fenêtre, jamais rouge ni magenta. Les références ont été corrigées
le 21 décembre 2026 (elles montraient l'autre octet).

## La ROM

À l'allumage, elle affiche le type de CRTC et ses mesures (`Values` : R12 relu, longueur de la VSYNC, interruptions avec
R3 = 0, R4, R31, port d'état), puis attend une touche :

| Touche | Programme | Durée |
|---|---|---|
| `1` | exemple court (`example/seethru.asm`) : image, demi, plein, image dans chaque ligne | 12 s |
| `2` | tests de contrôle (job 24, `jobs/controls.py`), 6 réglages de 5 s, fenêtre C0 10-30 | 33 s |
| `3` | démo : pages de texte, puis le faisceau lumineux | 75 s |
| `4` | tests de contrôle sous une forme qui garde aussi un CRTC 2 en phase (`jobs/type2.py`), 7 réglages | 38 s |

## La suite `CrtcLab/CrtcLabSuite.MatchesTheRealCpc/<cas>`

Elle se trouve dans `TestShaker.cpp` et tourne toujours (environ 25 s au total). Chaque cas allume un CPC 464 avec `TEST.ROM`
en slot 1 et le CRTC indiqué. Il capture le menu au bout de 8 s, presse la touche, puis capture chaque réglage au milieu de
ses 5 s. Chaque capture doit être identique au pixel près à sa référence. Une capture sans référence fait échouer le test :
elle reste dans `crtclab/<cas>/` du répertoire de travail du test. On la compare à la photo, puis on la copie dans
`reference/<cas>/`.

| Cas | CRTC | Touche | Comparé aux photos du lab |
|---|---|---|---|
| `C0_example` | 0 | 1 | `images/example.png` |
| `C0_controls` | 0 | 2 | `log/cpc2/control-00.jpg` à `control-05.jpg` (identiques sur les CPC 3 et 4) |
| `C0_beam` | 0 | 3 | `log/cpc2/beam.jpg`, `beam2.jpg` (le faisceau, propre en dehors du faisceau) |
| `C0_type2` | 0 | 4 | `log/cpc2/test4-00.jpg` à `test4-06.jpg` |
| `C1_example` | 1 | 1 | `log/cpc5/example.jpg` (tout l'écran couleur du border) |
| `C1_controls` | 1 | 2 | `log/cpc5/control-00.jpg` à `control-05.jpg`, avec le petit pointillé du réglage 05 |
| `C2_type2` | 2 | 4 | `log/cpc664/test4-00.jpg` à `test4-06.jpg` (R8 sans effet : le CRTC 2 n'a pas de SKEW) |

Les menus (`menu.png`) affichent les mêmes valeurs que les photos `type.jpg` :
- CRTC 0 : `30 0033 06 00 FF FF 00 00`. Le compte de VSYNC vaut `0032` sur la photo du CPC 2, alors que le CPC 1 a lu 51
  (`#33`) puis 50 selon les essais : c'est la gigue de la boucle de mesure. Le port d'état lit `FF` comme sur les CPC 2
  et 4 ; les CPC 1 et 3 lisent `78`.
- CRTC 1 : `00 0066 06 00 00 20 00 FF`.
- CRTC 2 : `00 0066 06 06 FF FF 00 00`.

Seul écart connu, dû au moniteur : avec R8 = `#10`, le SKEW laisse un caractère de border au début de chaque ligne. La
démo le cache avec R2 = 51 : le CTM 644 ne le montre pas, Sugarbox le dessine (colonne à gauche de `C0_beam`). Voir
`RealCpc/README.md`, partie 5.
