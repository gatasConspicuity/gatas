# GATAS Pulse enclosure prototype

Open `GATAS_Pulse_Case.mitcad` in MitCAD. It contains reference meshes of the supplied board and MT-102 switch, plus four printable solids: case base with fixed SMA and rear end walls, lid with locating rim, Pico TPU plug and charger TPU plug. The separate rear support sleeve is no longer used; any old sleeve STL is obsolete. This is a prototype and has not been fitted to physical hardware.

The cavity is driven by `InnerLength` (105.1 mm), `InnerWidth` (86.7 mm) and `CaseHeight` (26 mm, inside floor to lid underside). Its fixed inside corner is X = 93 mm, Y = -137.1 mm. `WallThickness` (currently 0.8 mm) grows the side and rear walls outward; `SMAWallThickness` (currently 0.8 mm) grows the SMA wall outward independently. The lid outline follows the exterior, while its locating rim, tabs and pilots follow the cavity directly. `OuterLength`, `OuterWidth`, `CaseX`, `CaseY`, `FloorZ`, `LidJointZ` and other derived results are hidden from the configuration form. Adjust their driving inputs instead.

The PCB underside is fixed at Z = 0. `BoxOriginZ = -PCB_Floor_Clearance` defines the inside floor; `FloorZ = BoxOriginZ - BottomThickness` defines the outside floor; `LidJointZ = BoxOriginZ + CaseHeight` defines the seated lid underside. Increasing floor thickness grows material downward without moving the cavity or board. Changing PCB-to-floor clearance moves the floor and lid while keeping the board and support tops at Z = 0. Shared `FrontMount1_*` and `FrontMount2_*` coordinates drive the front posts, tapered bases and pilots together; rear mounts keep their existing board coordinates. The lid and switch retain their existing assembly display moves, which are separate from the seated lid datum.

The provisional black charger USB reference has a fixed `BlackChargerUSBDepth` of 4.8 mm, retained from its previous geometry, and its inner end stays 4 mm inside the near cavity face. It no longer stretches with case wall thickness. This is reference geometry, not a measured connector specification. Derived switch dimensions and obsolete rear-sleeve controls are hidden, and the enclosure timeline is grouped by function.

The named parameters include `Pico_X`/`Pico_Z` and `Charger_X`/`Charger_Z` for moving the rounded USB openings. Their sizes, the switch well, side tabs, screw pilots, lid rim and TPU plug fit are adjustable as well. The charger opening is based on the P1 BQ25606 USB-C footprint, whose connector position and module height are provisional; only the first Pico footprint is treated as a Pico, and the second represents the GPS.

The SMA wall is part of the base and has three complete square openings. Four fixed posts have 1.7 mm blind pilot holes for PCB mounting screws; the bottom has no sleeve openings. The PCB also rests on edge rails. **Assembly remains unverified:** the new rear posts can obstruct the board's previous sliding path into the fixed SMA wall. Check the complete assembly path before printing or using this base; the board reference mesh could not be used by MitCAD's assembly-path check. Check screw length and pilot fit on a test print. The 1 mm SMA wall and rail support need a physical strength and fit test.

The rear wall is fixed to the case base; the lid has no rear panel. The PCB must be installed with both end walls in place, and the assembly path remains unverified. The lid lifts vertically after removing its four side screws. The locating rim currently projects 3 mm below the lid, is 2 mm wide, and has a 0.2 mm per-side gap to the inside of the case; adjust `LidRimHeight`, `LidRimWidth` and `LidRimClearance` for your printer. It helps locate the lid and provides a longer path for splashes, but is not a gasket or a waterproof seal.

The lid has four internal tabs with blind 1.9 mm pilots for 2.4 mm thread-forming screws; the screws enter through 2.7 mm clearance holes in the case sides. The current wall thickness is 0.8 mm, the tab-to-wall gap 0.2 mm, the tab thickness 4 mm and the pilot depth 3 mm. Nominal distance from the outer wall to the pilot bottom is `WallThickness + SideTabGap + 3 mm` (currently 4 mm); allow a margin when selecting screw length and check the actual screw's head, thread and printed pilot fit before assembly. These lid screws do not pass through the PCB.

The switch is horizontal in a recessed, rounded-corner well opening through the top of the lid. The supplied model includes a nut and washers, with a 6.1 mm bushing and the lid hole set to 6.5 mm. Check the actual switch and its movement, fastener arrangement, wiring and mounting clearances. Allow slack in the switch wires to remove the lid. The switch mesh is for visualization and is not included in the STL exports.

The LED hole is 3.2 mm for a nominal 3 mm LED and is intended for a separately wired lid LED. The TPU plugs have 0.15 mm interference per side and a 2.1 mm insertion depth; tune `CapInterference` and the depth to the TPU, printer and connector, and check retention and connector clearance. Print the lid top-face down. The switch well floor forms a bridge across the recess, and the horizontal side screw holes may need support or cleanup depending on the printer. Inspect the slicer preview before printing.

The updated base passed the solid geometry check. Earlier lid and PCB insertion checks predate the four-post arrangement and do not establish that the revised case can be assembled. No board triangles were found inside conservative vertical removal envelopes for the switch and its well. The PCB reference mesh is non-manifold and these checks do not prove physical fit or clearance of unmodelled parts. The P1 charger, actual GPS, battery and wiring are not fully represented; their clearances and physical fit remain unverified. The local P1 seller PDF gives the 26 × 17 mm board and 27 mm overall length, but does not specify the USB-C socket's height or the installed height above the main PCB.

## Parametric validation — 31 December 2026

The refactor preserved all 45 body bounding boxes and volumes within 0.000001 mm / mm³ at the original settings. The four printable bodies passed MitCAD solid geometry checks; the model review had no errors or non-informational findings. Original parameter settings and assembly display placement were restored after trials.

| Input | Values rebuilt on copies, mm unless stated |
| --- | --- |
| Side/rear wall | 0.6, 2.4, 3.2 |
| SMA wall | 0.6, 1.6, 3 |
| Bottom | 0.8, 2 |
| PCB-to-floor clearance | 2, 5 |
| Inside height | 24, 30 |
| Inside length | 104.6, 107.1 |
| Inside width | 86.2, 88.7 |
| Switch rotation | 0°, 90°, 270° |
| Charger selection | Both options |

These trials had no feature failures, but they are **not a validated fit range**. At 104.6 mm inside length a rear post protrudes slightly beyond the outer rear wall. At 90° switch rotation the well protrudes 0.4 mm beyond the current lid outline; reposition the switch before using that orientation. The final model retains 105.1 mm inside length and 180° switch rotation.

Actual face geometry was also checked with the lid seated, at the baseline and three interacting settings: side/SMA/bottom thicknesses 0.6/3/2 mm and 3.2/0.6/0.8 mm, and PCB clearance/inside height 5/30 mm. Both base and lid remained valid with no mutual overlap. Cavity X/Y faces stayed at 93/198.1 and -137.1/-50.4 mm during thickness changes; all four rim gaps remained 0.2 mm, PCB pilot tops remained at Z = 0, and all four lid pilots stayed coaxial with the case bores.

The base thickness analysis found approximately 0.8 mm minimum. The lid analysis flagged four regions in the shallow ON/OFF lettering, down to approximately 0.399 mm between engraved details; these need slicer inspection. Base and lid STLs were regenerated with the base bottom down and lid top down. Slicer toolpaths, board insertion, wiring, strength and physical print fit were not validated in this pass.
