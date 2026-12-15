# Disquettes de test sur machines réelles

Ce dossier rassemble les disquettes de test utilisées pour confronter Sugarbox aux vrais CPC. Chaque essai a son dossier, qui contient :

- la disquette (`.DSK`) ;
- ce qu'affiche CLAUDESTRAD, un autre émulateur (`claudestrad_crtc0.png`, `_crtc1.png`, `_crtc2.png`, `_6128plus.png`) ;
- dans `photos/`, les photos des vraies machines, au format AVIF. Une photo nommée `crtcN_m4_…` a été prise avec une carte M4, qui retarde l'interruption d'un top.

**La référence est toujours la photo, jamais CLAUDESTRAD.**

Les autres documents :

- `LISEZMOI.md` : l'inventaire (disquette, commande, captures et nombre de photos de chaque essai).
- `ETAT_DES_LIEUX.md` : les résultats de Sugarbox sur chaque essai, avec les écarts regroupés par cause.
- `outils/` : le banc qui produit l'état des lieux (`etat_des_lieux.py`, lecture du texte des écrans et des captures, rapport HTML, `verdicts.json`).

Les mesures écrites pour Sugarbox (programmes P1 à P35 de `realcpc.dsk` et cartouches `plus*.cpr` du 6128 Plus) sont dans `../RealCpc` : sources, `build.sh` et README avec les résultats.

## Lancer un essai

1. Insérer la disquette.
2. Taper la commande de `LISEZMOI.md`, en général `RUN"<NOM>"`.
3. Photographier l'écran de résultat ; `RUN` relance l'essai.

Particularités :

- **6128 Plus :** les essais PLUS… se lancent depuis le BASIC de la cartouche, ce qui demande `F1` au menu.
- **Lecteur de disquette :** les essais FDC…, SEEKJIT…, READYTST, SPINDOWN et ROTATION utilisent la disquette présente dans le lecteur A.
  - **FDCRES efface la piste 20 :** utiliser une disquette sans importance.
- **Lecteur des photos :** les photos ont été faites avec un émulateur HxC, pas avec un lecteur 3". Les durées qui dépendent du moteur (READY, rotation, ralentissement) ne servent donc pas de référence pour le lecteur.
- **PlayCity :** NMICUR et PCSON en ont besoin.

## Ce que mesure chaque essai

Dans le tableau, « µs depuis le calage » désigne le temps compté depuis une synchronisation sur l'interruption, au moyen d'un `HALT` puis d'une glissade de `NOP`.

### Interruptions et Z80

| Essai | Ce qu'il mesure | Lecture du résultat |
|---|---|---|
| INTPOS | Frontière d'instruction à laquelle le Z80 accepte l'interruption (IM 1), pour `LD A,(nn)`, `EX (SP),HL` et `NOP` répétés, l'instruction étant décalée de D = 0 à 7 µs. | µs depuis le `HALT` jusqu'à l'entrée dans l'interruption, une colonne par D. |
| INTPOS2, INTPOS3 | Même mesure, calée sur une glissade de `NOP`. INTPOS3 ajoute `INC HL`, `LD (HL),A` et `LD A,R`. | Idem. |
| INTREP | INTPOS3 répété 24 fois par case, pour faire apparaître la dispersion. | µs − 3200. Une notation a+k×N signifie : de a à a+k, la valeur a+k sortant N fois sur 24. |
| HALTPOS | Effet de K `NOP` avant le `HALT` sur la frontière acceptée (`LD A,(nn)`, D = 0 à 7). | µs depuis la sortie du `HALT`. |
| HALTPEND | Instant de l'interruption suivante quand `EI` est suivi de `HALT` ou de `NOP`, en IM 1 et IM 2. | µs depuis la sortie du dernier `HALT`. |
| HALTTEST, HALTTST2 | Position de l'interruption par rapport au `HALT`, rendue par des barres de couleur. | Écran graphique, à comparer au pixel aux photos. |
| INTLAT, INTLAT1 | Durée d'une boucle de 300 interruptions (1 s) pour `NOP`, `INC HL`, `LD A,R`, `LD (HL),A`… : le coût de l'acceptation de l'interruption selon l'instruction. | Nombre de tours par mesure. |
| VSINT, VSINT1 | Instant de la VSYNC et de l'interruption qui la précède, pour R2/R3 du firmware (46, &8E) et d'une démo (50, &0D). | µs depuis le calage. VSINT plante sur un vrai CRTC 2. |
| Z80TYPE | Famille du Z80 : `OUT (C),0` (NMOS ou CMOS), et bits X/Y de F après `SCF`/`CCF` (Zilog, NEC, ST). | Comptes sur 255 essais. |

### CRTC et Gate Array

| Essai | Ce qu'il mesure | Lecture du résultat |
|---|---|---|
| CRTCTEST | Identification du type de CRTC par ses registres lisibles (R12, R14, R31), le bus flottant sur `&BE00`, la durée de la VSYNC. | Valeurs écrites et relues, comparées à la valeur attendue par type. |
| R0ZTEST | Écriture de R0 (dont R0 = 0) à différentes positions de C0 et de la ligne. | Délai jusqu'à la VSYNC suivante, en unités de 12 µs. |
| VSYNCTST | Position de l'image selon le début de la VSYNC. | Écran graphique : rangées numérotées et bord rouge. |
| KUKU | `CLG 1` puis R6 = 0 : ce que le CRTC trace après la fin de l'affichage. | Ligne continue ou en tirets (compendium 18.3.2). |
| PALA14, PALA14B | Décodage de la banque mémoire par le PAL : `OUT &7FC4`, `&3FC4` et `&01C4`. PALA14B ajoute la valeur de R15. | PALA14 : nombre de sélections sur 16 essais. PALA14B : configuration relue en `&4000`. |
| INKBORD, INKMODE, INKPOINT, INKTEST | Instant où un changement d'encre, de bordure ou de mode prend effet dans la ligne. | Écrans graphiques à lire au pixel. |
| HSYNCPOS, HSYNCW | Position et largeur de la HSYNC vues par le moniteur. | Colonnes ondulées : la forme dépend du moniteur. |
| CADRAGE | Grille de cadrage. | Zone visible de chaque moniteur ; ce n'est pas un test de défaut. |
| VHOLDTST | Comportement du moniteur selon la VSYNC (V-HOLD). | Écran à comparer aux photos. |

### PPI et son

| Essai | Ce qu'il mesure | Lecture du résultat |
|---|---|---|
| PPIRACE | Course entre l'interruption et la lecture du clavier : lectures fausses pendant 10 s, sans toucher le clavier. | Nombre de lectures fausses (aléatoire : environ 300 sur un vrai CPC). |
| AYLECT | Relecture des volumes du AY après un lecteur de musique qui laisse le PSG en mode sélection. | Valeurs relues contre valeurs écrites. |
| AYSEQ | Séquence d'écritures d'un lecteur de musique utilisant des POKE. | Registres écrits contre registres relus. |
| AYTRAME | Une trame de POKE reconstituée, avec ou sans clavier et lecteur de musique. | `07 09 0C` attendu partout. |
| NMICUR | NMI de la PlayCity. | 8 mesures en µs (hexadécimal). |
| PCSON | Horloge des YMZ de la PlayCity. | À l'écoute : filmer une boucle complète avec le son. |

### Contrôleur et lecteur de disquette

| Essai | Ce qu'il mesure | Lecture du résultat |
|---|---|---|
| FDCTEST | Journal des octets d'état et de résultat du µPD765 sur une suite de commandes. | Journal en hexadécimal. |
| FDCTEST2, FDCTEST3 | Batterie de commandes (READ DATA sans TC, …) comparées à CLAUDESTRAD. FDCTEST3 écrit `RESULT3.BIN`. | « OK » ou différence, test par test (une touche entre deux tests). |
| FDCRES | Résultat de la commande FORMAT (C, H, R, N) et taille des secteurs relue par READ ID. | Octets du résultat. |
| SEEKJIT | 16 SEEK de 2 pistes, méthode de FatMag2. | Durée en tours de boucle. |
| SEEKJIT2 | Étalonnage, puis 8 SEEK de 2 pistes. | État avant et après, ST0, PCN. |
| SEEKJIT3 | Durée d'une boucle `SENSE INTERRUPT`, contrôleur au repos et pendant un SEEK. | µs par tour. |
| SEEKJIT4 | SEEK de 1 à 32 pistes, aller et retour. | Tours de boucle. |
| READYTST | Montée en vitesse : temps entre l'allumage du moteur et READY. | Trames de 20 ms. |
| SPINDOWN, SPINDWN2 | Vitesse restante du moteur après une coupure : coupures longues pour SPINDOWN, de 1 à 5 trames pour SPINDWN2. | Trames de 20 ms jusqu'au retour de READY. |
| ROTATION | Durée de 200 tours de disquette. | Trames (2000 pour 300 tr/min). |

### 6128 Plus

| Essai | Ce qu'il mesure | Lecture du résultat |
|---|---|---|
| PLUSDMA | Instant où le drapeau DMA est posé après la PRI, pour un canal seul et pour 3 canaux. | µs par canal, puis carte des drapeaux sur 128 µs. |
| PLUSDMA2 | Interruptions DMA des 3 canaux avec PAUSE 30. | Barres rouge (PRI), verte (canal 0) et jaune (canal 2). |
| PLUSIM2 | Interruptions normales (PRI = 0) en IM 2 et IM 1, avec ou sans routine de l'ASIC, IVR = 0 ou 1. | Nombre d'interruptions par trame et instant de chacune (unités de 10 µs). |

### Disquettes sans capture

| Dossier | Contenu |
|---|---|
| `MESURES_A` | La plupart des essais sur une seule disquette, avec un menu numéroté (`RUN"MENU`). |
| `SERIE` | Les mêmes essais, préparés pour la série CRTC 0 / CRTC 2. |
| `Z80TEST` | z80test de Patrik Rak : `z80full.dsk` (version complète, longue) et `z80ccf.dsk` (SCF/CCF seulement). Le résultat attendu est « all tests passed ». |
| `ACID` | Suite acid de Kevin Thacker : `cpc` (Gate Array, interruptions), `crtc` (CRTC 1 et 2), `disc_fdctest3` (FDC), `plus` (ASIC, `asic1`/`asic2`), `ppi`, `psg`, `z80tests` (`cpu.dsk`). Chaque programme affiche `OK` ou `FAIL` par point testé. |

## Ajouter un essai

1. Créer un dossier au nom de l'essai, avec la disquette et une capture de Sugarbox ou de CLAUDESTRAD.
2. Mettre les photos des vraies machines dans `photos/`, nommées selon la machine (`crtc1_sans_m4_…`).
3. Ajouter une ligne dans `LISEZMOI.md` et dans le tableau ci-dessus.
4. Une fois l'essai passé dans le banc, porter son verdict dans `outils/verdicts.json` et dans `ETAT_DES_LIEUX.md`.
