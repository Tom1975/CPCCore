# État des lieux de Sugarbox sur les disquettes de test (2026-11-19)

Moteur : CPCCore `feature/monitor-afc-model` à `aa04c5d` (modèle du moniteur ajusté sur T5).
Chaque essai de `LISEZMOI.md` a été lancé dans Sugarbox (banc `Explore`) sur CRTC 0, 1, 2 (ou le 6128 Plus) :
138 lancements. Le texte de l'écran est lu dans la RAM vidéo, celui des captures CLAUDESTRAD par OCR, et les
photos des vraies machines ont été lues une par une. **La référence est la photo**, pas CLAUDESTRAD.

| Verdict | Nombre | Sens |
|---|---|---|
| conforme | 22 | même résultat que la photo |
| différent | 39 | la photo contredit Sugarbox |
| douteux | 36 | photo avec M4, essai aléatoire, écran graphique à lire au pixel, ou banc à revoir |
| sans référence | 41 | pas de photo pour cette machine (texte comparé à CLAUDESTRAD seulement) |

Rapport détaillé (captures Sugarbox et CLAUDESTRAD, écarts de texte, photos, verdict et note par lancement) :
`BUILD/SugarboxV2/etat_des_lieux/rapport/index.html`, régénéré par `outils/rapport.py` depuis
`outils/verdicts.json`.

## Écarts, regroupés par cause probable

| # | Domaine | Essais | Constat (photo contre Sugarbox) |
|---|---|---|---|
| 1 | Interruption, CRTC 1 | INTPOS, INTPOS2, INTPOS3, INTREP, HALTPOS (CRTC 1) | Sur CRTC 1, l'interruption est acceptée une frontière d'instruction plus tard que dans Sugarbox : `LD A,(nn)` 3286 au lieu de 3282 (INTPOS), 67 au lieu de 63 (INTREP)… Les mêmes essais sont conformes en CRTC 2. En CRTC 0, seules des photos avec M4 existent, et elles donnent le même résultat que le CRTC 1 : **photo CRTC 0 sans M4 à faire**. |
| 2 | Décodage de la banque (PAL) | PALA14, PALA14B | `&01C4` sélectionne la banque sur les 3 machines (Sugarbox : non). Par `&3FC4` : oui sur les CPC CRTC 0 et CRTC 2, non sur le CPC CRTC 1 ; avec la valeur de R15 sur ce dernier (PALA14B). Dépend du PAL de la machine, pas du CRTC. |
| 3 | FDC, durée des commandes | SEEKJIT, SEEKJIT3, SEEKJIT4 | Une boucle `SENSE INTERRUPT` prend 165 µs sur le vrai, 124 µs dans Sugarbox. Les SEEK durent environ 1,6 fois plus longtemps (SEEKJIT 183/184 contre 103). SEEKJIT2 est conforme. |
| 4 | Lecteur : moteur (**HxC, pas un lecteur 3" : sans référence**) | READYTST, SPINDOWN, SPINDWN2, ROTATION | READY monte après 27-28 trames (Sugarbox 8). Après une coupure : 16 à 23 trames (Sugarbox 5 à 8), et 10 à 14 pour une coupure de 1 à 5 trames (Sugarbox 1 à 5). Rotation ≈ 293 tr/min (2050 trames pour 200 tours ; Sugarbox 2013). |
| 5 | FDC, FORMAT | FDCRES | Le résultat de FORMAT vaut C=piste, H=2^N ; Sugarbox rend des octets C/H incohérents, et un FORMAT avec un autre N ne change pas la taille des secteurs relue par READ ID. |
| 6 | CRTC 0, écriture de R0 | R0ZTEST (CRTC 0) | **Les deux vrais CRTC 0 divergent** (2026-11-20) : la photo GT65 voit l'écriture de R0 une µs plus tôt sur 3 cases (`OUTI` C0≈66, `OUT(C),A` C0≈64 et ≈66), la photo CTM644 donne exactement Sugarbox. Puces à identifier. |
| 7 | CRTC 2, R0=0 | R0ZTEST (CRTC 2) | **Corrigé** (2026-11-20) : `R0=0 C4=38 C9=7` donnait 3562 / 832 contre 1429 / 2496 ; la bascule « dernière ligne » n'est plus recadencée quand C0 déborde (P11, PROVISIONAL). |
| 8 | CRTC 0 | KUKU | Le vrai CRTC 0 trace une ligne continue, Sugarbox une ligne en tirets (comme le CRTC 2, qui est conforme). **Contredit le compendium 18.3.2** (tirets sur CRTC 0 et 2) : test `DISABLED_`, puces des CRTC 0 à identifier (2026-11-20). |
| 9 | Bus flottant | CRTCTEST (CRTC 0) | `&BE00` lu entre 120 et 255 sur le CPC de la photo GT65, **255 fixe sur l'autre CRTC 0 (photo CTM644) comme Sugarbox**. Causes 6, 8, 9 : deux variantes de CRTC 0 ? (2026-11-20, puces à identifier) |

## Douteux (à reprendre)

- **Moniteur** : HSYNCPOS, HSYNCW (colonnes ondulées : même structure, amplitude à mesurer comme T5) ; CADRAGE
  (zone visible de 3 moniteurs : donnée pour la fenêtre visible) ; VSYNCTST **corrigé** (2026-11-20) : le moniteur suit
  la C-VSYNC du Gate Array (fin de la 2e HSYNC), l'image monte d'une rangée comme sur la photo.
- **Écrans graphiques à lire au pixel** : INKBORD, INKMODE, INKPOINT, INKTEST, HALTTEST, HALTTST2.
- **Aléatoire** : PPIRACE (vrai 300 à 307 lectures fausses, Sugarbox 284), INTLAT (11 lignes sur 12 identiques ; la
  1re mesure `NOP` varie d'une machine à l'autre : 30642 à 30678, Sugarbox 30718).
- **Plantage** : VSINT en CRTC 2. Avec R2=50, R3=&0D, le vrai se bloque et l'image **défile** (aucune VSYNC n'arrive au moniteur : VSYNC fantôme ?) ; le compendium (schéma p156) et Sugarbox donnent une VSYNC pour R3l=13. Test `DISABLED_`, mesure `RUN"CRTC"` touche 4 (2026-11-20).

## Conformes

INTPOS, INTPOS2, INTREP, HALTPOS en CRTC 2 ; VSINT en CRTC 0 et 1 ; CRTCTEST en CRTC 1 et 2 ; R0ZTEST en CRTC 1 ;
Z80TYPE ; KUKU en CRTC 1 et 2 ; AYLECT, AYSEQ ; SEEKJIT2.

## Banc à compléter

- **6128 Plus** (PLUSDMA, PLUSDMA2, PLUSIM2) : banc complété (2026-11-20, `EXPLORE_CART_MENU` : `FN1` au menu de la
  cartouche). PLUSDMA conforme après le séquenceur DMA (P12) ; PLUSDMA2 : rectangle jaune absent sur la photo, non
  expliqué ; PLUSIM2 conforme (valeurs à ±1 selon la phase de départ, 2 phases sur 10 donnent la photo).
- **PlayCity** (NMICUR, PCSON) : non branchée dans la configuration du banc (NMICUR rend `FFFF`).
- **FDCTEST2, FDCTEST3** : en 4 minutes émulées ils n'atteignent que le test 8 / 6. Ils se comparent à CLAUDESTRAD,
  et aucune photo n'existe.
- **Z80TEST** (z80full, CRTC 1, 2026-11-20) : « Result: all tests passed. », comme la photo.
- **ACID** (2026-11-20, banc Explore avec `EXPLORE_TXTLOG` : tout ce qui passe par TXT OUTPUT) :
  - CPU, INOUT, ITEST (490), RTEST (625), PSG (20) : tout passe.
  - PPI : « ppi i/o decode (f5xx) » corrigé (le CRTC ne pilote le bus que pour A9 = 1, `Sig.cpp`, test
    `Compendium_5.CrtcDoesNotDriveTheBusOnAnInToItsWritePorts`) : 23/23.
  - CPCTEST : « CPC int (HSYNC width) » échoue sur CRTC 0, 1 et 2 : la 1re lecture du PPI tombe sur la µs de la fin de
    la VSYNC (Sugarbox : finie ; attendu : encore active). Mesure demandée (RealCpc README, partie 0). « GA I/O
    decode » saute en 0 : BC non initialisé dans le programme (défaut du test).
  - DMATEST (Plus) : un échec, « dma int request test » : canal 2 avec IVR bit 0 = 1, #00 attendu, #10 lu. Rejoint
    PLUSDMA2 ; mesure P13 (cartouche `RealCpc/plusc.cpr`).
  - TEST (Plus) : « sprite ram mask » échoue sur les entrées 0FC0 à 0FE6 seulement, avec des valeurs attendues
    incohérentes (80, F4, 20 pour des pixels de 4 bits) : la table déborde sur la mémoire du firmware (artefact).
  - CRTCTEST : « I/O decode test » (2026-11-23) **ne tourne pas sur un 6128** : la boucle (#4D7B) écrit #FF sur les
    65 536 ports en partant de #0000 ; avec A15=0 la PAL prend #FF comme configuration RAM 7, #4000-#7FFF passe sur la
    page 7, le programme (#4000-#7084) disparaît et le Z80 glisse jusqu'à une boucle `JR C` (#A7E1). Un vrai 6128 ferait
    de même : c'est un test pour 464 sans extension. Banc : section `[464DDI]` (CPC464FRDDI1.cfg, CRTC 1) dans un
    `TestConf.ini` de travail, `CPCCORE_TEST_NO_CHDIR=1`, touche `1` (UM6845R) à la tranche 700 ; 0,34 s par port,
    environ 6,2 h émulées en tout.
  - CRTCTEST, suite (2026-11-23) : le programme **force le type 3** (`LD A,#33` en #400C, après la touche) : sans
    `POKE &400D,&31`, toutes les attentes sont celles du CRTC du Plus. Lancé seul : `MEMORY &3FFF:LOAD"CRTCTEST",&4000:
    POKE &4020,&lo:POKE &4021,&hi:POKE &400D,&31:CALL &4000` (entrée de la table des tests #409A : r8=0 #40AC, r8=1
    #40C3, R8 count lines #41D8) ; écran plein = attendre une touche. **Type 1** : PASS partout sauf « vsync r8 »
    r8=1, r8=3 et « htot/2 » (tables communes à tous les types, sans doute d'un Plus ; mesure demandée, README RealCpc
    partie 0) et « R8 - count lines » : seule la 1re paire de mesures après l'écriture de R8 diffère (R8=1 : 9A 99 au
    lieu de 9A 9A ; R8=3 : 4E 4C au lieu de 4E 4D), la table est celle du type 1. Essai « R8 entrelacé fixe
    ParitéFrame » (0 ou 1) : déplace les écarts, rejeté. Non résolu.
  - FDCTEST (`disc_fdctest3/cpc_fdctest.dsk`, 2026-12-21, copie de la disquette, 40 pistes simple face, NEC D765AC-2,
    MFM seul). Corrigé dans `FDC.cpp` (tests `FDC_*` de `TestFDC.cpp`) : SENSE INTERRUPT sans interruption rend #80 (bloquait
    « Testing drive... ») ; phase résultat de SCAN quand le secteur manque ; SCAN : un octet #FF du CPU vaut « peu importe » ;
    FORMAT avec GPL=0 ne finissait jamais (256 octets de GAP 3, PROVISIONAL) ; FORMAT lecteur non prêt : C=piste, H=2^N,
    R=SC, N ; ST0 donne la tête de la commande, même sur un lecteur simple face.
    Résultat, toute la table d'une traite : 22 passent, 40 échouent, 2 demandent un lecteur double face, 4 neutralisés
    (`RET`) car **le programme de test est fautif** d'après le désassemblage : « read track (MFM) » et « read / write data
    overrun (multi sector) » écrivent leur tableau de comparaison par-dessus le firmware (#BB00) ou le programme ;
    « format (all GPL) » relit une 2e fois les résultats de READ TRACK et attend sans fin. Parmi les échecs, au moins 9
    tests n'écrivent aucune valeur attendue (ils comparent aux restes du test précédent : read / write data overrun
    (single sector), write / read sector avec le mauvais registre, format 512K*9 then 8KB, format (512K * 11), format
    (force data error), format id/read track (all N)) ; « read track (SK=1 / SK=0) » attendent un compteur sur 4 octets
    là où le programme en range 2. À reprendre : l'initialisation « Marking deleted data sectors » échoue en piste 12
    (WRITE DELETED DATA : ST0 #40, ST1 #04) ; « format (ss) » attend pour le 2e FORMAT les C/H/N du 1er (table copiée ?,
    « format (all filler) » attend C = C des ID) ; « scan ... (sector not found) » attend ST0 = #00.
- MESURES_A, SERIE : rien à lancer (2026-11-23). Ce sont des regroupements (menu) des essais qui ont chacun leur dossier
  (MESURES_A : CRTCTEST à Z80TYPE ; SERIE : HSYNCPOS, INK*, INTLAT, INTPOS, PALA14*, PPIRACE, VSINT), sans photo propre.

## Outils (`outils/`)

| Fichier | Rôle |
|---|---|
| `etat_des_lieux.py` | lance les essais dans Sugarbox (banc `Explore` de CPCCore : `EXPLORE_DISK`, `EXPLORE_RUN`, `EXPLORE_KEY_AT`, `EXPLORE_KEY_EVERY`, `EXPLORE_DUMP`) |
| `screen_text.py` | texte de l'écran depuis la RAM vidéo (police de la ROM 6128) |
| `png_text.py` | texte d'une capture CLAUDESTRAD (OCR par la même police) |
| `rapport.py`, `verdicts.json` | rapport HTML et verdicts tirés des photos |

Les photos AVIF se convertissent en PNG avec le décodeur de Windows (WIC, PowerShell) : elles sont dans
`BUILD/SugarboxV2/disquettes_photos_png`.
