# Changelog

All notable changes to this project. The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and
versions follow [Semantic Versioning](https://semver.org/). One version number covers all plugins in this repository.

## [Unreleased]

## [1.1.0] - 2027-01-02

### Added

- **VR180 LUT (3D):** applies a `.cube` colour LUT with adjustable, keyframable intensity. It replaces the combination of a mask,
  LUT (3D) and Mask: Apply, which can leak memory in Shotcut 26.11.15.

### Known issues

- Removing a filter, or undoing adding it, does not free its memory until Shotcut is closed, because of a bug in Shotcut
  ([shotcut#2008](https://github.com/mltframework/shotcut/issues/2008)). It matters most for VR180 Face Blur, at about 70 MB each
  time for 3840×1920 video. If memory runs low, save the project and restart Shotcut.
- The known issues of 1.0.0 still apply.

## [1.0.0] - 2026-12-31

First release, with Windows downloads of the three OpenFX plugins.

### Added

- **VR180 Face Blur:** finds, tracks and permanently blurs faces at matching depth in both eyes. Keeps chosen people visible by
  number, and single unrecognized things by letter.
- **VR180 Stereo Placer:** places text, titles and logos in 3D in both eyes from one track, with distance, yaw, pitch, roll,
  field of view and IPD.
- **VR180 Anaglyph Preview:** shows side-by-side and top-bottom 3D video for red/cyan or red/blue glasses while editing.

### Known issues

- After adding or pasting VR180 Face Blur, its settings do nothing until the project is saved and reopened, because of a bug in
  Shotcut ([shotcut#1998](https://github.com/mltframework/shotcut/issues/1998)).
- Shotcut 26.11 must be started with `--experimental` each time to load the plugins.
- The Linux and macOS builds of VR180 Face Blur have not been tested.

[1.1.0]: https://github.com/geoff604/shotcut-vr180-tools/releases/tag/v1.1.0
[1.0.0]: https://github.com/geoff604/shotcut-vr180-tools/releases/tag/v1.0.0
