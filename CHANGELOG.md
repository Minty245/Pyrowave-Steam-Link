# Changelog

## Unreleased

- Frame (layer v7.41): a second layout for full colour HEVC, side by side: the gaze insets' colour in a column to the right of
  the picture instead of below it. For RuBi on Linux, where AMD's encoder stops at 4352 rows. Windows streams are unchanged.

## 1.2.4

Fixes a black picture with RuBi's full colour; nothing changes for Pyrowave streams.

- Frame (layer v7.40): switching RuBi's Colour to Off and back at the same video size left the old picture buffers in the
  layer's table. From the third time on in one stream the table was full, most of the new buffers were dropped again, and the
  headset showed black until the size or colour mode changed. Old buffers now go as soon as Steam Link makes new ones, which
  also frees their memory while full colour is off. The fault was there for HEVC and AV1.

## 1.2.3

A tidier app, and AV1 support on the headset for RuBi 1.1.

- Pyrowave Link: descriptions moved into **?** tooltips (hover, or click to keep one open), so every page fits without
  scrolling. Settings that don't apply right now are hidden, Colour is a 4:2:0 / 4:4:4 choice on the Stream page, and an
  arrow next to a setting puts it back to its default (a second click brings yours back). Same settings and values as before.
- Pyrowave Link: sliders move from step to step and no longer jitter (also in the SteamVR dashboard).
- Frame (layer v7.38): when RuBi sends AV1 instead of HEVC, the headset sets its hardware decoder up for AV1 and rebuilds
  the full colour as for HEVC. Nothing changes for Pyrowave and HEVC streams.

## 1.2.2

Lower latency for HEVC full colour (Steam Link Full Colour); nothing else changes.

- Frame (layer v7.37, decoder 7.37): the full colour rebuild no longer holds up Steam Link. Steam Link gets each
  decoded picture back right after the hardware decode, the rebuild runs alongside, and its "finished" signal travels
  with the shared picture; the compositor checks it just before using the picture (it is normally long done: Steam
  Link holds each frame about 18 ms before showing it). Steam Link counted the rebuild as decode time, which it plans
  its display schedule around. Measured in VRChat with 4:4:4 Foveated: the extra decode time from full colour went
  from about 2 ms to about 1 ms, and full colour's total cost on the stream side from about 3.2 ms to about 2 ms.
  Off switch on the Frame: `touch ~/.local/lib/slp/FC_SYNC_REBUILD` (then restart SteamVR). If anything it needs is
  missing, it falls back to the old behaviour and says so in the log.

## 1.2.1

Clearer wording; no change to streaming.

- Pyrowave Link: the main latency figure is now **stream latency**, game to decoded picture, the same span Steam Link's
  debug graph adds up. The old "total" (render to photon) included the Frame's wait to show the picture and read far
  higher than the graph; it is still given in the line under the figures.
- Frame package: install.sh and README.txt also name Steam Link Full Colour, which uses this headset part for its HEVC
  full colour (Steam Link Full Colour 0.6.0 ships this package and installs it from its own app).

## 1.2.0 - 2026-12-04

Headset support for Steam Link Full Colour 0.4.0's `mode=444f` (4:4:4 only where you look), and optional Steam Link
pacing switches on the PC. Builds now come from a GitHub workflow, attached to each release.

- Frame (layer v7.34, decoder 7.34): HEVC full colour layout 4 from Steam Link Full Colour 0.4.0 (`mode=444f`):
  4:4:4 in the gaze insets only, Steam Link's own 4:2:0 in the wide views (their chroma interpolated within each
  view's own rows), the packed picture 1.5x tall instead of 2x. The marker check only accepts it for four stacked
  square views, 64-aligned. `unpack_test` covers it: matches on 16- and 10-bit and padded surfaces; gaze insets at
  the same quality as full 4:4:4.
- PC (backend, app): optional Steam Link pacing patches, off by default, in Advanced > Steam Link pacing:
  "Faster stall recovery" (Steam Link's pacing comes back 4x faster after a hitch) and "No slow-submit reset" (no
  encoder restart and keyframe when a frame takes over 10 ms to hand to NVENC). Live, in memory only; each site is
  found by a code pattern and left alone if it doesn't match or something else already changed it.

## 1.1.0 - 2026-11-17

Headset support for HEVC full colour from [Steam Link Full Colour](https://github.com/Minty245/Steam-Link-Full-Colour)
(install the Frame package with `--full-colour`), installer fixes, and like-for-like latency numbers in the README
(Pyrowave matches Steam Link's HEVC).

- Frame (layer v7.33, decoder 7.33): HEVC full colour does less work per frame. The rebuild covers only the
  picture's rows (the rows below stay black from the clear at import: a quarter of the work in 4:2:2, half in 4:4:4),
  and the shared images use the GPU's compressed tiling (UBWC) where the driver allows, as Pyrowave's full colour has
  since v7.22 (`RGBA_LINEAR` turns it off). `power_probe.sh` also keeps a fixed-name copy of its result
  (`power-latest.txt`).
- Frame (layer v7.32, decoder 7.32): HEVC full colour layout 3, the tiled 4:4:4 of Steam Link Full Colour 0.2.0 (Cr in
  64x64 blocks whose quarters sit in the chroma samples over the block, so reds are coded at their own area's foveation
  QP; less red noise in the sharp centre). Layout 2 (Full Colour 0.1.x) still works. `unpack_test` covers both.
- Frame (layer v7.31, decoder 7.31): HEVC full colour at any stream width. The Frame's decoder pads its surfaces (1280
  wide decodes into 1344, 704 into 768, 6832 tall into 6848); v7.30 only rebuilt packed pictures that filled the surface
  exactly and showed the others as plain 4:2:0 (scrambled colour away from 768 wide). The unpacker now reads the
  picture inside the padded surface (padding repeats the last column) and the layer logs a packed picture that does not
  fit. `unpack_test` takes optional padding (`pad_w pad_h`).
- `collect_stall.sh` also collects the kernel's video / GPU messages and where each vrlink / vrcompositor thread is
  waiting, and keeps a fixed-name copy of the newest archive (`stall-latest.tar.gz`).
- Install-Frame.ps1: `-Package <file or folder>` installs a specific Frame package (a folder: its newest one).
- Frame (layer v7.30): HEVC full colour keeps working across 4:2:2 / 4:4:4 switches. Steam Link reallocates its frame
  surfaces at every switch and the driver reuses their handles; the layer's tables kept the old entries, so a new 4:4:4
  surface could be described with an old 4:2:2 size, vrcompositor refused the picture, and frames flashed between full
  colour and the packed picture. Reused handles now replace their entries. `fc_test.c` covers it.
- Frame (layer v7.29): vrcompositor swaps in the rebuilt picture for 10-bit stream surfaces too (HEVC Main10, as Steam
  Link sends it); before, only 8-bit (Pyrowave) views were swapped, so HEVC full colour was unpacked but never shown.
  `fc_test.c` runs with 10-bit surfaces when `SLP_FC_10BIT=1`.
- Frame (layer v7.28): HEVC full colour now works when vrlink opened the decoder before the layer loaded (the usual
  case). The layer keeps its own read-only view of the stream buffers for such sessions (released when vrlink
  reallocates them), so the marker is seen and pictures are rebuilt. In v7.26 these sessions were never watched and
  vrcompositor showed the packed picture as plain 4:2:0; v7.27 looked the buffers up in the process map, which does not
  work (the driver reports every buffer at offset 0). The log now says when the stream can't be read or has no marker.
- Frame (layer / decoder v7.26): HEVC full colour for Steam Link Full Colour (a separate PC driver). While full colour
  is armed, stock HEVC sessions are watched for its in-band marker; vrlink's decoder surfaces are imported read-only,
  and each decoded packed 4:2:2 / 4:4:4 picture is rebuilt into the shared 10-bit image vrcompositor samples (the same
  handover as Pyrowave's full colour). Stream surfaces may now be up to 8 tiles tall. Host test:
  `frame/decoder/unpack_test.cpp`.
- Frame (layer v7.25): image barriers cover every mip level and layer of the blur pyramid and the stability history
  (before, only the first). Edge smoothing and motion-compensated stability were tried (v7.23/v7.24) and removed: no
  visible gain in the headset, and the smoothing looked worse.
- Installers: skip Steam libraries that no longer exist; the uninstaller finds SteamVR in other libraries; both Frame
  install routes offer to reboot the Frame at the end; `tools/shutdown_probe.sh` for unclean-shutdown reports.

## 1.0.0 - first public release

- PC: SteamVR driver + backend (v54): Pyrowave in place of NVENC HEVC for Steam Link, foveated prefilter with gaze,
  region-weighted rate control, safety brake, full colour (4:4:4) option; Steam Link's own 4:2:0 conversion steps
  (sharper chroma downsample, luma adjustment) and a peripheral colour blur that keeps true brightness; a log of
  vrlink's NVENC configuration and QP maps; ANSI-safe data paths for non-ASCII user folders.
- Frame: Vulkan layer + decoder (v7.22): GPU Pyrowave decoding per stream (HEVC streams untouched), headset filters,
  full colour into the compositor with compressed 10-bit images, default output mode 1, lower GPU work per frame (filters
  folded into the full-colour pack, faster blur pyramid).
- Pyrowave Link 2.7: one default tune with per-setting Default / Mine A/B buttons, Pyrowave on/off in the header,
  bigger dashboard overlay, Sharper colour, Luma adjustment and "Colour blur keeps
  brightness" toggles.
- Installers: PC (no admin, Settings > Apps entry), Frame (user space only), optional SSH push to the Frame.
