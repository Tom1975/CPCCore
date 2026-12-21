# Couverture de tests du compendium CRTC

Source : *The Amstrad CPC CRTC Compendium* v1.11 (Logon System, `ACCC1.11-FR.pdf`,
CC BY-NC-ND 4.0). Ce fichier liste chaque section du compendium, l'état de sa
couverture par les tests unitaires de CPCCore et ce qui reste à tester.

Convention :
- un test écrit depuis le compendium qui échoue est préfixé `DISABLED_` : la
  liste des tests désactivés est la liste du travail d'émulation restant
  (`--gtest_also_run_disabled_tests --gtest_filter='Compendium_*'`) ;
- les nouveaux tests sont regroupés par chapitre : `TEST(Compendium_<chap>, ...)`,
  avec le § cité en commentaire ;
- les tests plus anciens (`CRTC_*`, `GateArray_*`, `Z80_IoTiming`) gardent leur nom
  et sont référencés ici.

Statuts : ✅ couvert · 🟡 partiel · ❌ à tester · ➖ non testable (texte didactique,
pas de comportement à vérifier).

## 1-3. Préambule, historique, généralités

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 1, 2, 3 | Préambule, licence, terminologie | ➖ | |

## 4. CRTC & CPC

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 4.1 | Table ROM européenne, durée d'un frame | ✅ | `CRTC_RegisterDefaults.MatchTheEuropeanRomTableAfterReset`, `CRTC_FrameTiming.StandardEuropeanFrameIs19968Microseconds` |
| 4.2 | Numérotation des CRTC | ➖ | |
| 4.3 | Vue générale des registres (bits par type) | ✅ | `Compendium_4.RegistersKeepTheBitsOfTheirType` (R0..R7, R12, R13 ; R3 sur 4 bits sur CRTC 1/2), R8/R9 : `CRTC_RegisterMasks.*` |
| 4.4.1 | Accès au CRTC (ports) | ✅ | `CRTC_RegisterMasks.R9KeepsOnlyFiveBits` |
| 4.4.2 | Instructions Z80A d'I/O, cycles d'attente du GA | ✅ | OUT : `Z80_IoTiming.*`, `Compendium_4.WriteTakenOnTheMicrosecondOfEachInstruction` ; IN : `Compendium_4.ReadTakenOnTheMicrosecondOfEachInstruction` (IN A,(C), IN A,(n), INI, IND), `Compendium_7.InReadsTheVSyncOnItsFourthMicrosecond` |
| 4.4.3 | Délais d'accès | ✅ | table complète : `Compendium_4.WriteTakenOnTheMicrosecondOfEachInstruction` (OUT (C),r8 / OUT (C),0 3e µs, 4e sur 3/4 ; OUT (n),A 3e ; OUTI / OUTD 5e ; 5 types), `Compendium_4.ReadTakenOnTheMicrosecondOfEachInstruction` (IN r8,(C), INI, IND 4e ; IN A,(n) 3e), `CRTC_BusInterface.*` |
| 4.4.4 | Dissection des OUT | ✅ | `CRTC_BusInterface.TState0IsTakenNow`, `Z80_IoTiming.*` |

## 5. Les autres circuits

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 5.1 | Décodage d'adresse : A14=0, A9-A8 = fonction ; n° de registre et valeur tronqués ; une I/O atteint tous les circuits décodés | ✅ | `Compendium_5.CrtcDecodesA14AndA9A8Only`, `OneOutReachesEveryDecodedChip`, `GateArrayNeedsA14OneOnTheCpcOld` |
| 5.1 (*) | PAL sélectionné avec A14=0 sur les machines à ASIC (le GATE ARRAY exige toujours A14=1) | ✅ | `Compendium_5.PalSelectedWithA14ZeroOnTheCpcPlus`, `PalNeedsA14OneOnTheCpcOld` |
| 5.2 | CPC+ : séquence de délockage ASIC (17 octets sur &BC00) | ✅ | `Compendium_5.AsicUnlockSequence`, `AsicUnlockWaitsForTheAcknowledgeByte`, `AsicSequenceWithAnotherStateLocks`, `AsicSequenceNeedsANonZeroRq00`, `AsicSequenceBrokenByAWrongByte`, `AsicSequenceIgnoredWithACrtc4` |

## 6. Construction d'un frame

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 6.1.1 | Comptage des caractères | ✅ | `CRTC_HorizontalCounter.WrapsFromR0BackToZero` |
| 6.1.2 | Synchronisations | ✅ | `CRTC_VerticalSync.AssertedWhenC4ReachesR7`, `CRTC_SyncWidths.*` |
| 6.1.3 | Affichage des caractères (DISPEN) | ✅ | `CRTC_DisplayEnable.BorderAssertedAtR1AndClearedAtNewLine` |
| 6.1.4 | Pointeur vidéo : adresse = R12.5-4 → A15-A14, C9.2-0 → A13-A11, VMA.9-0 → A10-A1 | ✅ | `Compendium_20.AddressOfTheVideoRam` (mot lu par le GA = son adresse, C9 0-7 et 2e ligne de caractères, 5 types) |
| 6.1.5 | Retards GA : affichage 1 µs après le pointeur CRTC | ✅ | `Compendium_6.CharacterDisplayedOneMicrosecondAfterItsAddress` (caractère 10 affiché pendant la µs C0=11, 5 types) |

## 7. Synchronisation

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 7.1 | Principes | ➖ | |
| 7.2 | VSYNC lue sur le port B du PPI (bit 0 = broche VSYNC du CRTC) ; IN A,(C) met A à jour à sa 4e µs (référence C0vs) | ✅ | `Compendium_7.PpiPortBBit0IsTheCrtcVSyncPin`, `InReadsTheVSyncOnItsFourthMicrosecond` |
| 7.3 | FAKE VSYNC : port B en sortie, bit 0 voudrait forcer la VSYNC | ✅ | `Compendium_7.FakeVSyncDoesNotOverrideTheCrtc` : d'après le compendium, ne fonctionne pas (ou mal) selon les CPC, le PPI est trop faible face au CRTC qui pilote la ligne ; l'émulation suit le CRTC |

## 8. Affichage, Z80A & Gate Array

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 8.1 | LD (HL),r8 : écriture RAM vue par le GA selon l'octet | ✅ | `Compendium_8.LdHlR8` (le GA lit la RAM à la fin de la µs, après les écritures du Z80) |
| 8.2 | LD (nn),HL (L à la 4e µs, H à la 5e) | ✅ | `Compendium_8.LdAaaaHl` |
| 8.3 | PUSH r16 (octet fort à la 3e µs, faible à la 4e) | ✅ | `Compendium_8.PushR16` |

## 9. Gate Array

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 9.1 | Pixelisation : ordre des bits par mode (0, 1, 2, 3) | ✅ | `Compendium_9.PixelBitsOfEachMode` |
| 9.1 | Mode 2 en avance d'1 pixel (GA 40007/40008/40010, ASIC 40226 ; pas ASIC 40489) | ✅ | `Compendium_9.Mode2PixelsAreOnePixelEarlyOnTheGateArray40010`, CPC+ aligné : `PixelsOfEveryModeAlignedOnTheCpcPlus` |
| 9.2.1 | Pixels parasites bord/mode 2 | ➖ | défaut d'alimentation, non émulé |
| 9.2.2 | Instant de prise en compte d'une encre : 2e octet du caractère affiché pendant la µs de l'I/O, quel que soit le mode (CRTC 4 : 1 pixel plus tôt en mode 2) | ✅ | `Compendium_9.InkTakenOnTheSecondByteOfTheIoMicrosecond`, `InkTakenOnTheSecondByteOfTheIoMicrosecondOnTheCpcPlus` (sans couleur intermédiaire), `InkOnePixelEarlierInMode2OnTheAsic40226`, `InkTakenOnEveryInstructionModeAndType` (OUTI / OUT (C),r8 / OUT (n),A × modes 0-3 × CRTC 0-4 ; a révélé le mode 3 non affiché sur CPC+) |
| 9.3.1 | Changement de mode : pris pendant la HSYNC-GA (≥ 2 µs), registre mis à jour à la 3e µs de l'OUT | ✅ | `Compendium_9.ModeChangeNeedsAHSyncOfTwoMicroseconds` (CRTC 0-4 ; mode pris de la 2e à la 6e µs de la HSYNC-GA) |
| 9.3.2 | Fenêtre de changement de mode CRTC 0/1/2 (écriture ≤ C0vs 51 avec R2=46, R3=14) | ✅ | `Compendium_9.ModeChangeWindowCrtc012` (les 10 lignes du schéma, C0vs 45 à 54) |
| 9.3.3 | Fenêtre de changement de mode CRTC 3/4 (écriture ≤ C0vs 52) | ✅ | `Compendium_9.ModeChangeWindowCrtc34` (les 10 lignes, C0vs 45 à 54) |
| 9.3.4 | Mode splitting : pixels « malaxés » (ancien mode sur 1 pixel M2, puis bits réutilisés) | 🟡 | Registre à décalage du GA (chargement, diviseur, mode au pixel 5/6) : `Compendium_9.ModeSplittingPixelsCrtc0/1/2` (§9.3.4.3, GA 40010). §9.3.4.1 R3.JIT : `Compendium_9.ModeChangeWithAnR3Jit` (2e µs : pas de changement, 3e µs : changement ; modèle : le latch du mode est validé quand H06 atteint 2, une chute de la broche pendant le 2e caractère de la HSYNC le remet à 0). §9.3.4.4 R3.JIT : `Compendium_9.ModeSplittingPixelsWithAnR3Jit` (CRTC 0/1/2, 16 couples de modes dont X→X : pixels 36-39 noirs, 40 dans le nouveau mode, schémas p65-68). Divergence : `DISABLED_ModeSplittingR3JitShowsAnExtraPixelOnCrtc2` (§9.3.4.4 : pixel 39 visible sur CRTC 2 ; chronogrammes p141 : fin du noir identique CRTC 0/2, suivie par l'émulation). GA 40007/40008 (bits à 1, HSYNC +1 pixel) : non émulé, seul le 40010 l'est. CRTC 4 : `Compendium_9.ModeSplittingPixelsCrtc4` (ASIC 40226, les 16 couples des tableaux p69-73 ; modèle propre à l'ASIC : pas de diviseur, décalages suivant la position dans l'octet, un seul mode décodeur/décalage basculé au 4e Pixel-M2). CRTC 3 (40489) : compendium muet (« à voir pour le 3 ») |

## 10. Registre R9

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 10.1 | R9 sur 5 bits | ✅ | `CRTC_RegisterMasks.R9KeepsOnlyFiveBits` |
| 10.2 | Prise en compte de R9 tant que C0 ≤ R0 | ✅ | `Compendium_10.R9WrittenDuringTheLineEndsTheRow` (5 types), `CRTC_Crtc0Vertical.R9WrittenDuringTheLine`, `CRTC_Crtc1.R9WrittenDuringTheLine` |
| 10.3.1 | Règles de comptage CRTC 0 | ✅ | `CRTC_Crtc0Vertical.*`. Mesures sur un vrai CRTC 0 (cpc-crtc-lab, job 8 : R9, R4, R5 écrits autour de la fin d'une ligne, 36 essais, décalage de la VSYNC suivante) : `Compendium_10.Crtc0Job8R9R4WrittenAroundTheEndOfALine`. Deux écarts corrigés (`CRTC_0.cpp`, ajustement confirmé avec C4=R4 et C9≠R9 : le C9 suivant est comparé à R5) : R9=0 écrit sur C0=1 de la dernière ligne puis remis à 7, +24 lignes (Sugarbox donnait +32) ; R4=C4 écrit pendant un ajustement R5=16 une fois C9>R9, +16 (Sugarbox donnait +56) |
| 10.3.2 | CRTC 1 | ✅ | `CRTC_Crtc1.R9WrittenDuringTheLine` |
| 10.3.3 | CRTC 2 (débordement de C9, R9 lié à la dernière ligne) | ✅ | débordement : `Compendium_10.R9BelowC9` ; R9 écrit pendant / après la HSYNC (dernière ligne, §12.4.2) : `CRTC_Compendium.Crtc2LineToLineRupture` |
| 10.3.4 | CRTC 3/4 : comparaison C9 ≥ R9, pas de débordement | ✅ | `CRTC_AsicVertical.C9CannotOverflow` |
| 10.3 | Tableaux p79-80 (R9 7→0 selon C9, C4=R4 ou non, R9 0→n) | 🟡 | `Compendium_10.R9TablesPages79And80` (les 6 tableaux, 8 cas, chaque branche des notes : R9 écrit sur C0=0, 1, 2, 10 et 42 > R1 ; non joués : CRTC 2 pendant la HSYNC et CRTC 2 du tableau R9 0→n, résultats non donnés), `Compendium_10.R9BelowC9`. Divergence : `DISABLED_Crtc0Table79Case8WrittenOnC0Below2` — la note (\*\*\*) du tableau 1 case 8 (CRTC 0, C0<2 : C9=0, C4+1) contredit §10.3.1.2, §12.2 et la note (\*\*) du tableau 6 ; l'émulation suit le texte. **Tranché par une mesure sur un vrai CRTC 0** (cpc-crtc-lab, job 8, 2026-12-19) : le texte a raison, `Compendium_10.Crtc0Job8R9R4WrittenAroundTheEndOfALine` |

## 11. Registre R5

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 11.1 | R5 sur 5 bits, ligne interlace en plus | ✅ | `Compendium_11.R5KeepsFiveBits`, `CRTC_Compendium.InterlaceAddsALineEveryOtherFrame` |
| 11.2.1-11.2.2 | Ajustement CRTC 0 | ✅ | `CRTC_Crtc0Vertical.AdjustmentCountsC9UpToR5`, `R5IsSampledUntilC0Equals2`, `Compendium_11.Crtc0R4R9WrittenOnTheLastLineOfAnAdjustment` (exemples 2 et 3 p83 : R4 ou R9 écrit après C0=2, et R9 sur C0=R0) |
| 11.2.3-11.2.4 | Ajustement CRTC 1 | ✅ | `CRTC_Crtc1.AdjustmentUsesC5`, `R4WrittenOnTheLastLine` |
| 11.2.5 | Ajustement CRTC 2 (C4++ à chaque C9=R9, R4/R9 pris pendant l'additionnel) | ✅ | `CRTC_Compendium.Crtc2AdjustmentUsesC5`, `Compendium_11.Crtc2R4R9WrittenOnTheLastLineCountDuringTheAdjustment` |
| 11.2.6 | Ajustement CRTC 3/4 | ✅ | `CRTC_AsicVertical.AdjustmentKeepsC4AtR4` |
| 11.3.1 | R5 modifié pendant l'ajustement, CRTC 0/2 (R5=C5+1 → fin ; R5<C5+1 → débordement) | ✅ | CRTC 0 : `CRTC_Crtc0Vertical.AdjustmentCountsC9UpToR5` ; CRTC 2 (fin et débordement jusqu'à 31) : `Compendium_11.Crtc2R5WrittenDuringTheAdjustment` |
| 11.3.2 | CRTC 1 (bug R5=0 pendant l'additionnel) | ✅ | `CRTC_Crtc1.R5ZeroDuringTheAdjustment` |
| 11.3.3 | CRTC 3/4 (fin immédiate) | ✅ | `CRTC_AsicVertical.R5LoweredEndsTheAdjustment` |
| 11.4.1 | R5 avant l'ajustement, CRTC 1/2/3/4 (évalué à chaque C0) | ✅ | `Compendium_11.R5WrittenAtTheEndOfTheLastLine` |
| 11.4.2 | CRTC 0 (R5 écrit après C0=2 ignoré) | ✅ | `CRTC_Crtc0Vertical.R5IsSampledUntilC0Equals2` |
| 11.5.1-11.5.4 | VSYNC en ajustement (C4 atteint en ajustement : R4+1 sur CRTC 0, R4+1/R4+2 sur 1/2, R4 sur 3/4) | ✅ | `Compendium_11.VSyncDuringTheAdjustment`. Restent : CRTC 0 bloquée si R7 écrit à C0<2, CRTC 2 fantôme pendant la HSYNC (couverts par §16.4.1, §15.4.4) |
| 11.6 | RFD (R5 0→≠0 à C0=R0) | ✅ | `CRTC_Crtc1.RuptureForDummies` |
| 11.6.1 | RFD et parité | ✅ | `CRTC_Compendium.Crtc1RfdParity` |
| 11.6.2-11.6.3 | IVM ON/OFF | ✅ | `CRTC_Compendium.Crtc1IvmOnOffFixesTheParity` |
| 11.6.4 | RFD et autres CRTC (sans effet) | ✅ | `Compendium_11.RfdOnlyOnCrtc1` |
| 11.7 | R6 et ajustement (border en ajustement ; CRTC 1 split-border) | ✅ | `Compendium_11.R6BorderInTheAdjustment` (0/1/2), `CRTC_AsicVertical.R6TestedAtTheLineStartOnly` (3/4) |
| 11.8 | Ajustement en interlace (R5 lignes sur chaque frame) | ✅ | `Compendium_11.AdjustmentOnEveryInterlacedFrame` (CRTC 0/1/3/4 ; CRTC 2 a une logique différente, non testée) |
| 11.9 | Ligne d'ajustement interlace (CRTC 2 : R8=0 pendant la ligne → last line annulée) | ✅ | `CRTC_Compendium.Crtc1InterlaceLineAfterR5` ; CRTC 2 : `Compendium_11.Crtc2InterlaceSwitchedOffDuringTheInterlaceLine` (R8=0 : C9 jusqu'à R9 puis C4=39 ; R4←C4 : fin de frame) |

## 12. Registre R4

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 12.1 | C4 sur 7 bits (débordement jusqu'à 127) | ✅ | `Compendium_12.C4OverflowsUpTo127` |
| 12.2 | CRTC 0 | ✅ | `CRTC_Crtc0Vertical.R4WrittenOnC0Equals0Or1OfTheLastLine` |
| 12.2.1 | RLAL CRTC 0 | ✅ | `CRTC_Crtc0Vertical.LineToLineRupture` |
| 12.3 | CRTC 1 (+ RLAL) | ✅ | `CRTC_Crtc1.R4WrittenOnTheLastLine`, `Compendium_12.Crtc1R4EqualsC4BeforeTheLastLineOfTheRow`, `Compendium_12.LineToLineRuptureCrtc134`, `Compendium_12.Crtc12LastLineMadeByAWriteOnEachPositionOfTheLine` |
| 12.4 | CRTC 2 | ✅ | voir 12.4.1-12.4.2 |
| 12.4.1 | Concept de dernière ligne (DL, GDL, DLP) | ✅ | `CRTC_Compendium.Crtc2HSyncOnC0ZeroCancelsTheLastLine`, `Crtc2PreviousLastLine`, `Compendium_12.Crtc2LastLineStaysPreviousWithoutHSync` (absence de HSYNC : DLP figé), `Compendium_10.R9TablesPages79And80` (R9 écrit sur C0=0 : ignoré par l'évaluation de C0=0, pris par l'évaluation sur mise à jour), `Compendium_12.Crtc2LastLineEvaluationOnC0Zero` (R4 sur C0=0 pris, R9 non ; GDL inactive sur la 1re ligne avant la HSYNC, réarmée après) |
| 12.4.2 | RLAL CRTC 2 | ✅ | `CRTC_Compendium.Crtc2LineToLineRupture` |
| 12.5 | CRTC 3/4 (+ exception CRTC 3 : R4=0 avec « ROM select » simultané) | ✅ | `CRTC_AsicVertical.C4Overflows`, RLAL : `Compendium_12.LineToLineRuptureCrtc134` ; exception CRTC 3 (I/O avec ROM select prise 1 µs plus tôt) : `Compendium_12.Crtc3TakesAnIoWithTheRomSelectOneMicrosecondEarlier` |

## 13. Registre R0

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 13.1 | C0 de 0 à R0 | ✅ | `CRTC_HorizontalCounter.WrapsFromR0BackToZero` |
| 13.2.1 | CRTC 0 : les 3 premières µs | ✅ | `Compendium_13.Crtc0LastLineEvaluatedOnTheFirstTwoMicroseconds` (R9 écrit sur C0=0/1/2, lignes C9=7 et C9=0 : sur C0=1 la ligne devient la première ligne additionnelle, §10.3.1.2), `CRTC_Crtc0Vertical.R4WrittenOnC0Equals0Or1OfTheLastLine`, `R5IsSampledUntilC0Equals2`, `Dumps_Disk.OverflowPreview2Crtc0` (R.V.I. Overflow, R0=1) |
| 13.2.2 | Gel de VSYNC | ✅ | `CRTC_Crtc0Vertical.VSyncFrozenByAShortLine` |
| 13.2.3-13.2.4 | Gel de ligne additionnelle, gel de C9 | ✅ | `CRTC_R0Zero.*` |
| 13.2.5 | R0=1 | ✅ | `CRTC_Crtc0Vertical.R0EqualsOneAlternatesC4` |
| 13.2.6 | R0=0 | ✅ | `CRTC_R0Zero.*` |
| 13.2.7 | RVLL CRTC 0 | ✅ | `Compendium_13.Crtc0RvllHiddenTwoMicrosecondLines` (tableau 1 p113), `Crtc0RvllWithR2Zero` (tableau 2). Relevé : chaque écriture de R0 tombe sur C0=0 de la ligne qu'elle dimensionne |
| 13.3 | CRTC 1 : R0 libre (R0=0 normal) ; bug OUTI | ✅ | `Compendium_13.R0ZeroIsANormalOneMicrosecondLine`. Bug OUTI (C0 déborde « dans certains cas ») : `Compendium_13.Crtc1R0EnlargedByOutiOnTheLineEndOverflows` (SHAKER `#019D`) ; `DISABLED_Crtc1R0From63To127ByOutiOnTheLineEndDoesNotOverflow` (SHAKER `#0037`, photo contraire au compendium, mesure demandée) |
| 13.3.1 | RVI (tableaux p116-118) | ✅ | `Compendium_13.Crtc1Rvi` (64 transitions), `AsicRvi` (lignes de compatibilité CRTC 3/4). Coquille : ligne C9 1→7 (3/4), R0.1 vaut 50 d'après sa séquence C0, pas 49 |
| 13.4 | CRTC 2 : traitements inhibés pendant la HSYNC, ½ µs de border avant C0=0, R0 libre | ✅ | `CRTC_Compendium.Crtc2*`, `Compendium_13.Crtc2R0ZeroCountsNormally` (R0=0 posé hors dernière ligne, cf. §12.4.1), `Compendium_13.Crtc2ShortLinesNeedR2AboveZero` (R0=3 : R2=0 garde le border, R2=1 non, CRTC 0 non) |
| 13.4.1 | RVLL CRTC 2 | ✅ | `Compendium_13.Crtc2Rvll` (lignes cachées ≥ 2 µs), `Crtc2RvllOneMicrosecondLines` (lignes cachées de 1 µs, C9 5-15) |
| 13.5 | CRTC 3/4 : R0=0 sans effet de bord | ✅ | `Compendium_13.R0ZeroIsANormalOneMicrosecondLine` |
| 13.6.1-13.6.3 | Chronogrammes de mise à jour de R0 | ✅ | `CRTC_R0Zero.Crtc0KeepsR0ZeroAndC0StaysAtZero`, `Compendium_13.R0UpdateChronograms` (5 types : R0 écrit pendant C0=R0 pris à temps, sur le C0=0 suivant trop tard ; R0=0→10 pendant un C0=0). La colonne de l'I/O dans OUT/OUTI : §4.4 |
| 13.7.1 | CRTC 1 : RFD par R0 prolongé (§13.7.1.2) | 🟡 | `Compendium_13.Crtc1LastLineCancelledDuringALengthenedR0GivesARfd` (R9 annulé pendant la prolongation : pas de fin de frame, ligne suivante sur R12/R13). À faire, besoin d'une référence CPC réel (CRTC 1) : (a) alternance « 1 frame sur 2 » de la répétition (variante R9) — dans l'émulation la ligne suivante repart de R12/R13 à chaque frame car C4==R4 garde l'état de rechargement (§17.4.2) ; (b) variante R4 (C9==R9, C4≠R4) — R12/R13 jamais pris dans l'émulation, « 1 frame sur 2 » + « C4 non remis à 0 » selon le compendium ; (c) R0 par OUTI (§13.7.1.1) |
| 13.7.2 | CRTC 0 : R0 agrandi à C0=1 de la dernière ligne | ✅ | `CRTC_Crtc0Vertical.R0EnlargedOnC0Equals1OfALastLine` |
| 13.8.1-13.8.3 | Offset selon C0 (écrans de 4, 2, 1 µs) | ✅ | `Compendium_13.OffsetOnEveryShortLineCrtc134`, `Crtc0R0ZeroNeverTakesTheOffset`, `CRTC_Crtc0Vertical.R0EqualsOneAlternatesC4`. Chronogrammes fins p128-131 non relevés |

## 14. Registre R3

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 14.1 | R3 : bits par type | ✅ | `CRTC_SyncWidths.VSyncWidthFollowsR3HighNibbleOnCrtc034Only` |
| 14.2 | Longueur VSYNC (R3h, 0=16, réécriture pendant la VSYNC) | ✅ | `CRTC_SyncWidths.VSyncLinesOnThePin`, `Crtc0ShorteningR3hDuringVSync` |
| 14.2 | CRTC 3/4 : C-VSYNC exige une VSYNC CRTC encore active à la 2e HSYNC (R3h=1 casse la synchro) | ❌ | |
| 14.3 | HSYNC : GA vs CRTC (noir, C-HSYNC ≤ 4 µs) | ✅ | `GateArray_HSyncBlack.BlackForTheWholeHSync` |
| 14.4 | HSYNC et position écran (tables C-HSYNC p135) | 🟡 | `GateArray_CHSync.*`. À faire : décalage de l'image par valeur de R3l < 6 |
| 14.5.1 | R3 modifié pendant la HSYNC, CRTC 0/2 (débordement de C3l, 0 à atteindre) | ✅ | `Compendium_14.R3lBelowC3lOverflows`, `CRTC_HSyncReentrancy.WritingR3lZeroDuringHSync` |
| 14.5.2 | CRTC 1 (R3l=0 annule la HSYNC) | ✅ | `CRTC_HSyncReentrancy.WritingR3lZeroDuringHSync`, `CRTC_Jit.R3ZeroDuringTheHSync` |
| 14.5.3 | CRTC 3/4 | ✅ | R3l augmenté autour de la fin : `CRTC_HSyncPin.R3lRaisedAroundTheEndOfTheHSync` (modèle provisoire, SHAKER #030E, RealCpc P42) ; débordement : `Compendium_14.R3lBelowC3lOverflows` ; pas de R3.JIT (§14.5.4.4, chronogramme p142) : `GateArray_HSyncBlack.NoR3JitOnTheAsic` (R3l=C3l pris sur sa µs → fin comme si programmé avant, OUTI et OUT (C),r8). Modèle : comparateur de fin continu, broche via la bascule synchronisée sur l'affichage |
| 14.5.4 | R3.JIT | ✅ | `CRTC_Jit.*`, `GateArray_CHSync.R3JitMovesTheEndByATState`, `Compendium_14.ModeTakenAfterR3WrittenOnC3l` (OUT (C),r8 et OUTI, R3 = 0 à 3) |
| 14.6 | Absence de HSYNC (R3l=0) | ✅ | `CRTC_HSyncReentrancy.NoHSyncEndWithR3lZeroOnCrtc01`, `CRTC_SyncWidths.HSyncWidthOnThePin` |
| 14.7.1 | Démarrage HSYNC CRTC 0/1/2 (R2.JIT) | ✅ | `CRTC_Jit.R2Jit*`, `GateArray_CHSync.R2JitKeepsTheCHSync` |
| 14.7.2 | Démarrage HSYNC CRTC 3/4 (1 µs plus tard) | ✅ | `CRTC_HSyncPin.AsicHSyncIsOneMicrosecondLate` |
| 14.7 | Position du noir HSYNC en pixels M2 par type (CRTC 0 : 5e, 1 : 6e, 2 : 4e, 3 : 17e, 4 : 19e) | ✅ | `GateArray_HSyncBlack.R2ProgrammedBefore` |
| 14.8 | HSYNC et interruptions | ✅ | `Compendium_27.InterruptPositionFollowsR3` |
| 14.9 | Schémas HSYNC : fin du noir VSYNC GA 1 pixel M2 après la fin de HSYNC (CRTC 0/1), simultanée (2/3/4) | ✅ | `Compendium_14.VSyncBlackEndsOnePixelAfterTheHSyncOnCrtc0And1` (`CRTC::VSyncBlackEndDelay`) |

## 15. Registre R2

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 15.1 | Généralités | ➖ | |
| 15.2.1-15.2.2 | HSYNC avec R2 prédéfini (C0=R2 non géré pendant la HSYNC) | ✅ | `Compendium_15.R2RewrittenDuringTheHSync` |
| 15.3.1-15.3.2 | Réentrance, HSYNC infinie | ✅ | `CRTC_HSyncReentrancy.*`, `CRTC_R0Zero.Crtc0HSyncIsProtected`, `CRTC_R0Zero.Crtc0HSyncPeriodWithR2Zero` (mesure d'un vrai CRTC 0, cpc-crtc-lab job 13 : avec R2=0, une HSYNC toutes les max(R0+1, R3l+1) µs arrondies au multiple de R0+1 ; 0/1 : 2 µs, 0/2 : 3, 1/2 : 4). À faire : rejouer les 17 essais du job 13 (1re interruption à la µs près, salve de HSYNC courtes pendant une VSYNC, R52) comme le job 8 |
| 15.3.3 | CRTC 0 : R3l modifié à la position de réentrance → nouvelle HSYNC sans remise à 0 de C3l | ✅ | `Compendium_15.Crtc0R3lRewrittenOnTheEndPositionRestartsTheHSync` (R2=11, R3l=10, R2←21 ; R3l inchangé : pas de reprise ; R3l←1 sur C0=21 : reprise au T-state de l'I/O, C3l 10..15,0,1, fin sur C0=28) |
| 15.3.4 | CRTC 1/2 (CRTC 1 : 2e C-HSYNC, CRTC 2 : non) | ✅ | `CRTC_HSyncReentrancy.Crtc1OverflowsWithAnInvisibleRestart`, C-HSYNC côté GA : `GateArray_CHSync.Crtc1SendsASecondOneWhenC0IsR2OnTheHSyncEnd` (schéma p152), `Compendium_15.ModeTakenDuringAnEndlessHSyncOnCrtc1Only` (H06 relancé : le mode est repris) |
| 15.3.5 | CRTC 3/4 | ✅ | `CRTC_HSyncReentrancy.Crtc234Overflow` |
| 15.4.1-15.4.3 | VSYNC pendant la HSYNC, CRTC 0/1/3/4 (sans problème) | ✅ | `Compendium_15.VSyncDuringTheHSync` |
| 15.4.4 | CRTC 2 : VSYNC fantôme | ✅ | `CRTC_Compendium.Crtc2GhostVSync`, `Crtc2NoGhostVSyncWithR2Zero`, `Compendium_16.R7WrittenWithC4OnEveryPosition` (bornes du chronogramme p156) |
| 15.5.1 | DISPEN pendant la HSYNC, CRTC 0/1/3/4 | ✅ | `Compendium_15.BorderLiftedDuringTheHSync` |
| 15.5.2 | CRTC 2 | ✅ | `CRTC_Compendium.Crtc2BorderNotLiftedDuringHSync` |
| 15.6 | CRTC 2 et HSYNC (récapitulatif, HSYNC qui déborde → C4 déborde) | ✅ | `CRTC_Compendium.Crtc2HSyncOnC0ZeroCancelsTheLastLine`, `Compendium_15.Crtc2HSyncExamples` (les 3 exemples p158 : R2=50/R3l=14 VSYNC fantôme, R3l=15 border + C4 déborde, R2=0 border + VSYNC). Modèle : la sortie HSYNC active sur C0=0 (débutée avant ou sur C0=0) inhibe l'évaluation DL ; DLP échantillonne le comparateur du dernier caractère de la HSYNC, avant le front qui fait avancer les compteurs. `Compendium_12.Crtc12LastLineMadeByAWriteOnEachPositionOfTheLine` : R4/R9 écrits sur chaque C0, refusés sur les seuls caractères de la HSYNC |
| 15.7.1-15.7.2 | Changer R2 sans perdre la synchro moniteur | ❌ | test moniteur : R2 46↔50 avec R0 temporaire, image stable |

## 16. Registre R7

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 16.1 | VSYNC quand C4 atteint R7 | ✅ | `CRTC_VerticalSync.AssertedWhenC4ReachesR7` |
| 16.2.1 | Affichage de la zone VSYNC (noir V26) | ✅ | `GateArray_VSyncBlack.TwentySixHSyncWhateverTheCrtcVSync`. Conséquence mesurée sur un vrai CRTC 0 (cpc-crtc-lab, job 15) : ce sont 26 *HSYNC* ; avec des HSYNC de 2 µs, le noir d'une VSYNC en milieu d'écran tombe à environ 12 lignes, ou à 1 ou 2 |
| 16.2.1 | Début du noir VSYNC par type (CRTC 0/2 : 5e pixel, 1 : 6e, 4 : 2e) | ✅ | `Compendium_16.VSyncBlackStartsInTheCharacterDisplayedWhenC4ReachesR7` (`CRTC::VSyncPinEdge` ; CRTC 3 non documenté, laissé au 1er pixel). À faire : cas R7.JIT (selon l'instruction) |
| 16.2.2 | Signal C-SYNC moniteur (V26=2 → C-VSYNC on, 6 → off) | 🟡 | `GateArray_CHSync.LengthFollowsR3l` (H06). À faire : C-VSYNC |
| 16.2.3 | Gestion de C-SYNC (XNOR, nouvelle VSYNC pendant V26 → remise à 0) | ✅ | `GateArray_VSyncBlack.*`, remise à 0 de V26 : `Compendium_16.ASecondCrtcVSyncRestartsTheTwentySixLines` |
| 16.2.4 | Tolérances du moniteur | ❌ | |
| 16.2.5 | Interactions CRTC/GA (nouvelle VSYNC CRTC pendant V26 → V26 remis à 0 ; CRTC 3/4 : C-VSYNC tant que la VSYNC CRTC est active) | 🟡 | `Compendium_16.ASecondCrtcVSyncRestartsTheTwentySixLines` (46 lignes sur CRTC 0/1/2, 26 sur 3/4, exemple p168). À faire : C-VSYNC moniteur des CRTC 3/4 |
| 16.3 | Protection de VSYNC (1) et (2) | ✅ | `CRTC_VerticalSync.RewritingR7DoesNotRestartTheVSync`, `CRTC_AsicVertical.InfiniteVSyncWithoutProtection`, `Compendium_16.C4ReachingR7DuringTheVSyncStartsNoOtherOne` (CRTC 0, 1, 2 ; SHAKER A `#0090`) |
| 16.4.1 | Conditions CRTC 0 (VSYNC bloquée, gel C3h) | ✅ | `CRTC_Crtc0Vertical.R7WrittenDuringALine`, `VSyncCounterFrozenWithR0Zero`, `VSyncFrozenByAShortLine`, `Compendium_16.R7WrittenWithC4OnEveryPosition` (C0=0..61, C9=0 et 3), `R7WrittenOnTheLastMicrosecondBeforeC4`. Précision donnée par les photos SHAKER (A `#0091`, D `#02EA`, `#02F2`) : le déblocage par R7 est échantillonné au début de ligne, R7 changé puis remis à C4 dans la même ligne ne débloque pas : `Compendium_16.Crtc0BlockedVSyncIsAllowedAgainAtALineStartOnly` |
| 16.4.2 | CRTC 1 | ✅ | `CRTC_Compendium.Crtc1VSyncStartedDuringALine`, `Compendium_16.R7WrittenWithC4OnEveryPosition` (C0=0..61, C9=0 et 3), `R7WrittenOnTheLastMicrosecondBeforeC4` |
| 16.4.3 | CRTC 2 (évaluée à toutes les valeurs de C0/C9) | ✅ | `Compendium_16.Crtc2R7WrittenDuringALine`, `Compendium_16.R7WrittenWithC4OnEveryPosition` (fantôme écrit de C0=R2 à R2+R3l-1, réelle sur R2-1 et R2+R3l : chronogramme p156), `R7WrittenOnTheLastMicrosecondBeforeC4` |
| 16.4.4 | CRTC 3/4 | ✅ | `CRTC_AsicVertical.R7WrittenWithC4StartsNoVSync`, `Compendium_16.R7WrittenWithC4OnEveryPosition` (C0=0..61, C9=0 et 3), `R7WrittenOnTheLastMicrosecondBeforeC4` |
| 16.5.1-16.5.4 | VSYNC différée (interlace) | ✅ | `CRTC_Compendium.InterlaceMidVSync`, `IvmVSyncDelayedOnOddC4` |
| 16.6 | VSYNC sans limites (scroll vertical par la 2e HSYNC) | ❌ | test moniteur |
| 16.7 | Le bon moment | ➖ | |

## 17. Registre R1

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 17.1 | DISPEN on à C0=0, off à C0=R1 ; pas après un débordement de C0 | ✅ | `CRTC_DisplayEnable.*`, `CRTC_Compendium.Crtc0NoDisplayAfterC0Overflow` |
| 17.2.1 | R1 ≤ R0 | ✅ | `CRTC_DisplayEnable.BorderAssertedAtR1AndClearedAtNewLine` |
| 17.2.2 | R1 > R0 : lignes répétées | ✅ | `CRTC_Compendium.R1GreaterThanR0RepeatsTheRows` |
| 17.3 | Mise à jour dynamique de R1 (2e égalité C0=R1 recharge VMA') | ✅ | `Compendium_17.SecondC0EqualsR1LoadsVmaPrimeAgain` (0/1/3/4) |
| 17.4.1 | VMA'/VMA quand C4=0, CRTC 0/3/4 | ✅ | `Compendium_17.FirstRowAtR12R13AndR1AboveR0` |
| 17.4.2 | CRTC 1 | ✅ | `CRTC_Crtc1.OffsetOnEachLineOfTheFirstCharacter`, `Compendium_17.R1WrittenAroundC0EqualsR1` (R1.JIT : R1 écrit sur C0=R1 retire le chargement de VMA', chronogramme p185) |
| 17.4.3 | CRTC 2 (+ bug AND VMA' avec R1=0) | ✅ | `CRTC_Compendium.Crtc2OffsetTakenAtR1OfTheLastLine`, `Compendium_17.R1WrittenAroundC0EqualsR1` (R1 écrit sur C0=R1 trop tard, chronogramme p186), `Compendium_17.Crtc2R1ZeroOnTheFrameStartOnlyAndsTheOffset` (bug AND : VMA = VMA de la dernière ligne AND R12/R13 ; R1 repassé à 50 sur C0=55 : première ligne = dernière ligne). Modèle : R12/R13 → VMA' par une impulsion AND puis une impulsion OR, gardées par DL, qui retombe entre les deux sur C0=0. La ligne additionnelle interlace (R5=0) est la dernière ligne de la trame : `Compendium_17.Crtc2InterlaceLineShowsTheNextRow` ; de même avec R5 : les lignes additionnelles continuent après la dernière rangée, `Compendium_17.Crtc2AdditionalLinesShowTheNextRows` (SHAKER A `#00AD`, B `#01FA` à `#0215`) |
| 17.5.1-17.5.2 | Prise en compte de R1=0 | 🟡 | CRTC 0/1/2 : `Compendium_17.R1ZeroTakenForTheNextLineUpToAnIoOnC0EqualsR0` (OUT(C),r8 débuté sur &3B..&3D pris, &3E trop tard). **DISABLED** : `R1ZeroTakenOnlyUpToAnOutStartedOnR0Minus4OnTheAsic` (CRTC 3/4 : le départ &3C donne encore le border dans l'émulation ; 1 µs de plus que le décalage ASIC de 4.4.3, non compris) |
| 17.6.1 | R1=R0 et C0=R0 : 1 µs de border | ✅ | `Compendium_17.R1EqualsR0GivesOneBorderMicrosecond`, `CRTC_SkewDispTmg.R1EqualsR0` |
| 17.6.2 | R1>R0 et C0=R0 : octet de border CRTC 0/2 | ✅ | `CRTC_Compendium.BorderByteWhenR1GreaterThanR0`, `Crtc0R0ZeroAlternatesBytes` |

## 18. Registre R6

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 18.1 | Border quand C4=R6, prioritaire sur R1 | ✅ | `Compendium_18.R6BorderBeforeC0EqualsR1` |
| 18.2.2 | Délais CRTC 0/2 (immédiat, définitif) | ✅ | `CRTC_Compendium.Crtc02R6BorderIsDefinitive` |
| 18.2.3 | CRTC 1 | ✅ | `CRTC_Crtc1.R6ZeroBorder` |
| 18.2.4 | CRTC 3/4 (testé au début de la ligne) | ✅ | `CRTC_AsicVertical.R6TestedAtTheLineStartOnly` |
| 18.3.2 | Conflits R6=0, CRTC 0/2 | ✅ | `CRTC_Compendium.R6ZeroOnTheFirstLine`, `R6ZeroConflictResolvedOnC0EqualsR1`. L'octet de border vient en premier, l'octet affiché ensuite : c'est l'ordre des deux étapes du compendium, sa phrase « ON au début du caractère » dit l'inverse ; tranché par les photos de SHAKER A `#009C` et `#009D` (CRTC 0 et 2) et du CRTC lab. Lacune du compendium, mesurée sur quatre vrais CRTC 0 (cpc-crtc-lab) : le SKEW de R8 (`#10`/`#20`) supprime l'alternance, et R8 seul donne trois niveaux dans la ligne : `Compendium_19.Crtc0SkewSwitchesTheR6ZeroAlternationOff`. Écrans des CRTC 0, 1, 2 contre les photos du lab : `CrtcLab/CrtcLabSuite.*` (`res/CrtcLab/README.md`). `DISABLED_Crtc0R6ZeroOnTheFirstLineDisplaysTheWholeLine` (photo KUKU) contredit par ces quatre machines. CRTC 0, R0=0 sur C4=C9=0 : la première ligne est une bascule rechargée à chaque remise à 0 de C0, R6=0 donne alors le BORDER jusqu'à la trame suivante (SHAKER B `#021B`, photo) : `Compendium_18.Crtc0R6ZeroWithR0ZeroBordersTheWholeFrame` |
| 18.3.3 | CRTC 1 (exception sur le dernier caractère du frame) | ✅ | `CRTC_Crtc1.R6ZeroBorder`, `Compendium_18.Crtc1R6ZeroOnTheLastCharacterOfTheFrame` (R4 = 0, 1, 38 × 9 positions de R6=0 : border annulable seulement si C4=R6=0 est déjà vrai sur le dernier caractère du frame, donc R4=0 ; sinon définitif, SHAKER `#03A4`) |
| 18.3.4 | CRTC 3/4 (R6=0 sans traitement spécial) | ✅ | `Compendium_18.AsicR6Zero` |

## 19. Registre R8

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 19.1 | Bits de R8 par type | ✅ | `CRTC_RegisterMasks.R8*` |
| 19.2.1 | BORDER ON | ✅ | `CRTC_SkewDispTmg.DelaysTheBorderOnCrtc034`. Note du §19.2 (« bits d'interlace non pris en compte » sous BORDER ON) contredite par un vrai CRTC 0 (cpc-crtc-lab, job 6) : avec R8=`#31`/`#33`, la ligne additionnelle reste ; `Compendium_19.Crtc0BorderOnKeepsTheInterlace` |
| 19.2.2 | BORDER OFF | ✅ | `Compendium_19.BorderOffDuringALine`. Le « À tester » (BORDER R6 atteint sous BORDER ON) est tranché par un vrai CRTC 0 (cpc-crtc-lab, job 46) : R8=`#00` ne l'annule pas, le border reste jusqu'à la trame suivante, même si R6 change ; `Compendium_19.Crtc0BorderR6ReachedUnderBorderOnStays` |
| 19.2.3 | Délai +1/+2 | ✅ | `CRTC_SkewDispTmg.DelaysTheBorderOnCrtc034`, `R1EqualsR0`, `NoSkewOnCrtc12` |
| 19.2.4 | Absence de condition C0=R1 (R1>R0) avec skew | ✅ | `Compendium_19.SkewDelaysTheR0BorderByWholeCharacters` (la ligne de retard SKEW est cadencée par caractère : le border de C0=R0 retardé occupe tout le caractère 0 ou 1) |
| 19.2.5 | Désintégration du border CRTC 0 | 🟡 | `CRTC_SkewDispTmg.Crtc0BorderDisintegration`, `Compendium_19.Crtc0BorderDisintegrationChronograms` (§19.2.5.1-19.2.5.3, 6 lignes des chronogrammes p197-198). Divergence : `DISABLED_Crtc0ComboBorder` (§19.2.5.4 : R8=#10 écrit sur C0=R1 trop tard pour ce caractère, alors qu'au §19.2.5.2 R8=#00 écrit sur C0=0 est immédiat ; chronogrammes à la µs, mesure à l'octet nécessaire) |
| 19.3.1-19.3.2 | Interlace : IS / IVM | ✅ | `CRTC_Compendium.InterlaceAddsALineEveryOtherFrame`, `InterlaceVideoModeAlternatesTheLines` |
| 19.3.3-19.3.4 | Restrictions, fonction mal aimée (interlace activé en temps réel) | ✅ | texte surtout didactique ; VSYNC plus tôt en IVM sur 0/1/3/4, pas sur 2 : `Compendium_28.IvmVSyncTwiceAsEarly` ; activation en cours de frame : tests §19.5-19.7 (`CRTC_Compendium.Crtc1IvmOnOffFixesTheParity`, `InterlaceMidVSync`, `InterlaceParityFrozenByR6`) |
| 19.4.1-19.4.4 | Programmation verticale en interlace par type | ✅ | `CRTC_Compendium.InterlaceVideoModeAlternatesTheLines` (N=8 : R9=6 sur CRTC 0, 3, 4, R9=7 sur CRTC 1), `Compendium_19.VerticalProgrammingInIvmByType` (R9=0 sur CRTC 0, 3, 4 : 1 ligne par frame ; CRTC 2 R9=7 : 8 lignes par frame, VMA change après 4 lignes ; CRTC 2 R9=6 : 7 lignes, C9=7 sur les frames impairs) |
| 19.5.2 | Parité CRTC 0 | ✅ | `CRTC_Compendium.InterlaceParityFrozenByR6`, `IvmVSyncDelayedOnOddC4`. Mesures d'un vrai CRTC 0 (cpc-crtc-lab, jobs 6 et 7) : R6=R4+1 avec R5=0 et R8=1 force la parité paire en une trame, sans détection (`Compendium_19.Crtc0R6EqualsR4PlusOneForcesTheEvenParity`) ; R6=C4 écrit en milieu de ligne compte comme « C4 atteint R6 » (`Compendium_19.Crtc0R6WrittenOnC4CountsAsReachingIt`). À tester : R6=R4+1 avec R5>0 compte aussi (job 6 d) |
| 19.5.3 | Parité CRTC 1 (tables p211-212) | ✅ | `CRTC_Compendium.Crtc1IvmOnOffFixesTheParity`, `Compendium_19.Crtc1ParityTables` (les 16 cas : ParitéFrame × C4.0 × R9.0 × C9.0, C9.0 à la 3e µs, après on, après off, ParitéFrame finale). Modèle : C9.0 est la bascule ParitéC9 ; 3e µs à l'I/O, 4e µs sur le caractère suivant |
| 19.5.4 | Parité CRTC 2 (SPLITC9) | ✅ | `Compendium_19.Crtc2SplitC9` |
| 19.5.5 | Parité CRTC 3/4 | ✅ | `CRTC_Compendium.IvmVSyncDelayedOnOddC4` |
| 19.6.1 | Ligne additionnelle interlace CRTC 0 | ✅ | `CRTC_Compendium.InterlaceParityFrozenByR6` |
| 19.6.2 | CRTC 1 | ✅ | `CRTC_Compendium.Crtc1InterlaceLineAfterR5` |
| 19.6.3 | CRTC 2 (+ bug IVM coupé pendant la ligne additionnelle) | ✅ | `CRTC_Compendium.InterlaceParityFrozenByR6`, `Compendium_11.Crtc2InterlaceSwitchedOffDuringTheInterlaceLine` (IVM coupé pendant la ligne additionnelle : C4 continue), `Compendium_19.Crtc2IvmOnTheFirstLineOfAnOddFrame` (IVM activé sur la ligne 0 d'un frame impair, C0=0/10/63 : nouvelle ligne 0, C9 d'adresse impair ; frame pair : pas d'effet). Modèle : bascule FE (fin de frame sans ligne additionnelle) ; pendant la ligne suivante, interlace && ParitéR6 la décode comme ligne additionnelle |
| 19.6.4 | CRTC 3/4 | ✅ | `CRTC_Compendium.InterlaceAdditionalLineCounters` |
| 19.7 | MID-VSYNC (ordre parité/VSYNC avec R7=0 : 0/1/2 vs 3/4) | ✅ | `CRTC_Compendium.InterlaceMidVSync`, `Compendium_19.MidVSyncWithR7Zero` (R7=0 : CRTC 0/1/2 MID-VSYNC sur le nouveau frame pair, CRTC 3/4 sur le nouveau frame impair) |
| 19.8.1 | Comptage IVM CRTC 0 | ✅ | `CRTC_Compendium.Crtc0Ivm*`. R9 impair, entrée en IVM sur chaque C9 et les deux parités : `Compendium_19.Crtc0IvmEntryWithAnOddR9` (SHAKER B `#013D` à `#018A` ; reste P43), sortie sur chaque C9 : `Compendium_19.Crtc0IvmExitWithAnOddR9` (`#013A`, `#03ED`). Le pseudo-code (ParitéFrame *inversée* si ParitéR6) contredit §19.5.2 et §19.6.1 (ParitéFrame *prend* ParitéR6) ; un vrai CRTC 0 donne raison à ces derniers (cpc-crtc-lab, job 6 : parité figée impaire, une ligne en plus à chaque trame), comme l'émulation (`CRTC::ClockTick0`, `even_field_ = !parity_r6_`) |
| 19.8.2 | Comptage IVM CRTC 1 | ✅ | `Compendium_19.Crtc1IvmCounting` (R9 impair) |
| 19.8.3 | Comptage IVM CRTC 2 | ✅ | `CRTC_Compendium.Crtc2IvmCounter`, `Compendium_19.Crtc2IvmRowPointerFollowsC9Ivm`, `Compendium_19.Crtc2IvmRowPointerGoesOnWhenC9Overflows` |
| 19.8.4 | Comptage IVM CRTC 3/4 (tables p237-240) | ✅ | `Compendium_19.AsicIvmCounting` (R9 pair ; tables complètes non relevées) |

## 20. Registres R12/R13

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 20.1-20.2 | Calcul du pointeur vidéo | ✅ | `Compendium_20.AddressOfTheVideoRam` (voir §6.1.4) |
| 20.3.1 | Mise à jour CRTC 0 (C4=C9=C0=0) | ✅ | `Compendium_20.OffsetTakenAtTheFrameStart`, `Compendium_20.OffsetWrittenAroundItsLoad` (chronogrammes p242-243, CRTC 0-4 : R12 pris sur C0=63, trop tard sur C0=0 ; CRTC 1 pris sur C0=0 ; CRTC 2 pris sur C0=R1, trop tard sur R1+1 ; ASIC : µs de prise = 4e µs de l'OUT) |
| 20.3.2 | CRTC 1 (à chaque C0=0 tant que C4=0) | ✅ | `CRTC_Crtc1.OffsetOnEachLineOfTheFirstCharacter`, `Compendium_20.OffsetWrittenAroundItsLoad` (modèle : latch VMA transparent pendant C0=0) |
| 20.3.3 | CRTC 2 (à C0=R1 de la dernière ligne) | ✅ | `CRTC_Compendium.Crtc2OffsetTakenAtR1OfTheLastLine`, `Compendium_20.OffsetWrittenAroundItsLoad` (modèle : latch VMA' transparent pendant C0=R1) |
| 20.3.4 | CRTC 3/4 | ✅ | `Compendium_20.OffsetTakenAtTheFrameStart` |
| 20.4 | Délais de prise en compte (renvoi §13.8 ; « 8 µs » entre R13 et R12, §13.6/§24.1) | ✅ | §13.8 pour la prise en compte. Les « 8 µs » ne sont pas un délai du CRTC mais la durée des instructions : `Z80_IoTiming.R13ThenR12AtTheEighthMicrosecond` (R13 à la 3e µs, R12 à la 10e : 7 µs d'écart, R12 dans la 8e µs) |
| 20.5 | Overscan bits (R12 bits 3-2 = 11 → retenue sur la page) | ✅ | `Compendium_20.OverscanBitsCarryIntoThePage` |

## 21. Registres en lecture

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 21.2.1-21.2.3 | Lecture du contenu des registres | ✅ | `CRTC_RegisterRead.Crtc0/Crtc1/Crtc2/Crtc34UseAThreeBitTable` |
| 21.3.2 | Status CRTC 0/2 (haute impédance) | 🟡 | `CRTC_RegisterRead.StatusPort` |
| 21.3.3 | Status CRTC 1 (bit 5) | ✅ | `CRTC_Crtc1.StatusBorderR6`, `Compendium_21.Crtc1StatusBorderR6AroundTheLineStart` (chronogramme p247 : lecture sur C0=61/62/63 → ancien état, sur C0=0 → nouveau, deux transitions) |
| 21.3.4 | Status CRTC 3/4 | ✅ | `CRTC_Compendium.AsicStatus1`, `AsicStatus2`, `Compendium_21.AsicStatus1OnEveryPosition` (bits 4 et 7 sur chaque C0), `Compendium_21.AsicStatus2OnEveryPosition` (bits 0, 1, 2, 5, 7 sur chaque C0 de 5 lignes) |
| 21.4 | Pas de dummy register sur CPC | ✅ | registre 31 : `CRTC_RegisterRead.Crtc0` / `Crtc2` (0), `Crtc1` (non nul), `Crtc34UseAThreeBitTable` (R15) |

## 22-25. Autres registres, fullscreen, trucs et astuces, temps fixe

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 22 | Curseur, light pen | ➖ | non câblés sur CPC |
| 23 | Fullscreen et centrage (48 × 272 caractères visibles sur CTM) | ❌ | test moniteur : zone visible |
| 24.1-24.10 | Trucs et astuces | ➖ | techniques de programmation (24.5 couvert par §4.4) |
| 25 | Temps fixe | ➖ | |

## 26. Durées des instructions Z80A sur CPC

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 26 | Durée en µs de chaque instruction (alignement 4T par le GA) | ✅ | `Compendium_26.InstructionDurations` : chaque ligne du tableau p281-282 (une ou plusieurs variantes d'encodage, branches prises/non prises, répétitions BC/B = 2/1). Colonne I/O (position de l'I/O dans l'instruction) : voir §4.4.3. Coquille du tableau : LD HX/LX,r fait 2 octets, pas 3 |

## 27. Interruptions

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 27.1 | R52 compte les fins de HSYNC (même R3=1), 6 interruptions par frame | ✅ | `Compendium_27.R52CountsEveryHSyncEndEvenWithR3One`, `SixInterruptsPerFrame` |
| 27.2 | Remise à 0 : dépassement de 51, RMR bit 4, 2e HSYNC après la VSYNC ; effacement du bit 5 à l'acquittement | ✅ | `Compendium_27.VSyncResetsR52AtTheEndOfTheSecondHSync`, `AcknowledgeClearsBit5OfR52`, `R52WrapsDuringTheVSyncWindow` |
| 27.2 | RMR bit 4 à C0=R2+R3-1 prioritaire sur l'incrément ; à R2+R3-2 : remise à 0 puis incrément | ✅ | `Compendium_27.RmrResetOneMicrosecondBeforeTheLastOneOfTheHSync`, `RmrResetOnTheLastMicrosecondOfTheHSyncWins` (la remise à 0 tient jusqu'à la fin de sa µs) |
| 27.3.1 | Armement quand R52 reboucle à 0 ; une seule interruption en attente | ✅ | `Compendium_27.OnlyOneInterruptPending` |
| 27.3.2 | Armement pendant la VSYNC (seulement si bit 5 = 1) | ✅ | `Compendium_27.VSyncRequestsAnInterruptOnlyIfBit5IsSet` |
| 27.3.3 | Z80 : EI retarde d'une instruction, HALT | ✅ | `Compendium_27.EiDefersTheInterruptByOneInstruction`, `HaltIsInterruptedLikeANopSled` |
| 27.4 | IM 1 : appel en #38 = 5 µs (RST #38 = 4 µs) | ✅ | `Compendium_27.Im1CallLastsFiveMicroseconds` |
| 27.5 | IM 2 : 7 µs | ✅ | `Compendium_27.Im2CallLastsSevenMicroseconds` |
| 27.6.1-27.6.5 | Instant de l'interruption par type (R3=14 : 15 µs après C0vs=R2 sur 0/1/2, 16 sur 3/4 ; R3=0 : aucune sur 0/1, 17 sur 2, 18 sur 3/4) | ✅ | `Compendium_27.InterruptPositionFollowsR3` |
| 27.7.1 | Course incrément de R52 / effacement du bit 5 | ➖ | non déterministe sur le matériel (dépend de la durée réelle de l'instruction qui suit EI) |
| 27.7.2 | Fiabilité : fin de HSYNC sur le dernier T d'une instruction → interruption après l'instruction suivante | ➖ | dépend du 1/16 µs propre au circuit (CRTC 1 variable d'un exemplaire à l'autre, GA 40008/40010) ; le compendium ne fixe pas l'issue pour le CRTC 0 de référence et conclut que c'est « hasardeux ». Cas NOP (déterministe : interruption à la fin du NOP) : `Compendium_27.InterruptPositionFollowsR3`, `HaltIsInterruptedLikeANopSled` |

## 28. Identification CRTC

Chaque méthode est un test de synthèse : elle doit distinguer les types comme sur le vrai matériel.

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 28.1.1 | Débordement de C4/C9 (R4=36, R9=7, R5=16 : VSYNC perdue au-delà de R7=36/37/38) | ✅ | `Compendium_11.VSyncDuringTheAdjustment` |
| 28.1.2 | VSYNC pendant la HSYNC | ✅ | `CRTC_Compendium.Crtc2GhostVSync` |
| 28.1.3 | Prise en compte de la VSYNC (R7=C4 avec C0>0) | ✅ | tests §16.4, `Compendium_28.VSyncLineCounterWhenR7IsWrittenDuringALine` (CRTC 0 : compteur à 0, R3h débuts de ligne ; CRTC 1 : à 1, 15 ; CRTC 3/4 : pas de VSYNC ; CRTC 2 non donné) |
| 28.1.4 | Longueur de la VSYNC | ✅ | `CRTC_SyncWidths.VSyncLinesOnThePin` |
| 28.1.5 | Longueur de la HSYNC (R3=0) | ✅ | `CRTC_SyncWidths.HSyncWidthOnThePin` |
| 28.1.6 | Border, visuellement | ✅ | tests §15.5, §17.6, §18.3, §19.2 |
| 28.1.7 | Mode interlace (R9=6/7 → VSYNC 2× plus vite sur 0/1) | ✅ | `Compendium_28.IvmVSyncTwiceAsEarly` |
| 28.1.8 | Status &BE00 | ✅ | `CRTC_RegisterRead.StatusPort`, `CRTC_Crtc1.StatusBorderR6` |
| 28.1.9 | Lecture &BF00 | ✅ | `CRTC_RegisterRead.*` |
| 28.1.10 | Status R10/R11 (bit 3 de STATUS 2 : CRTC 3 vs 4) | 🟡 | `CRTC_Compendium.AsicStatus2`, `Compendium_21.AsicStatus1OnEveryPosition`, `AsicStatus2OnEveryPosition`. Bit 3 CRTC 3 vs 4 : le compendium est au conditionnel (« sous réserve de tests complémentaires »), rien à affirmer |

## 29. Identification CPC

| § | Sujet | Statut | Tests / à faire |
|---|---|---|---|
| 29.1.1 | Fonctions étendues : délockage sur CPC+ seulement | ✅ | voir §5.2 |
| 29.1.2 | Bug PPI port C : le registre de commande ne remet pas le port C à 0 sur CPC+ | ✅ | `Compendium_29.PpiControlWordResetsPortCExceptOnTheCpcPlus` |
| 29.1.3 | Bug PPI port B : port B en sortie non relisible sur le CPC « low-cost » | 🟡 | CPC « old » relisible : `Compendium_29.PpiPortBOutputReadsBackOnTheCpcOld`. Low-cost : ➖ (non confirmé par le compendium, pas de modèle de machine low-cost) |
