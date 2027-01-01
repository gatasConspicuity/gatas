# Repository Guidelines

## Project Structure & Model Organization

`GATAS_Pulse_Case.mitcad` is the editable MitCAD model. It contains reference meshes and the case base, lid, and two TPU plugs. The `GATAS_*_prototype.stl` files are printable exports; the rear support sleeve is obsolete. `switch.stl` is a reference mesh, and the JPG files document the switch. Consult `README.md` for dimensions, assembly notes, and known limitations.

## Design & Development

Open the `.mitcad` file in MitCAD to inspect or edit the design. Use its named parameters, such as `Pico_X`, `Charger_Z`, `LidRimClearance`, and `CapInterference`, for applicable adjustments. Keep dimensions in millimetres and use descriptive names consistent with existing parameters. Preserve reference geometry and avoid unrelated changes.

Regenerate affected STL exports after changing printable solids. Review their orientation in a slicer: the lid is intended to print top-face down. Inspect bridges, horizontal screw holes, and any required supports before printing. There is no build script or automated test suite in this directory.

## Validation Guidelines

Run MitCAD solid geometry checks on modified parts and inspect the resulting exports. Check clearances and assembly paths, especially insertion of the PCB past the rear posts and into the fixed SMA wall. The board reference mesh is non-manifold, so a model check alone cannot establish physical fit. Record what was checked and identify unverified hardware, wiring, and print-fit assumptions. Use test prints to assess screw pilots, TPU retention, and mechanical strength.

## Commits & Pull Requests

Recent repository commits use short, imperative-style subjects, such as `Refactor Webserver`. Describe the specific enclosure change in the subject. In pull requests, explain the reason, affected parts and parameters, regenerated exports, and validation performed. Include screenshots or slicer views when they help reviewers assess geometry, and link related issues when available.

## Agent Instructions

Follow the repository-wide instructions supplied for this workspace. Prefix shell commands with `rtk`, using `rtk run` when no dedicated subcommand applies. Preserve existing user changes and do not edit `src/vendor/` unless explicitly requested.
