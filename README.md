# Sectronyx SBIX

High-performance Windows/WinPE disk imaging and deployment tool written in C++.

SBIX was designed as a fast, deterministic and recovery-focused raw imaging format for backup, restore and deployment workflows under Windows PE and standard Windows environments.

Current repository version: **0.1**

---

# Goals

The project was built around a few core principles:

- Very fast sequential imaging
- Reliable restore behavior
- Deterministic image verification
- Recovery-safe interrupted backups
- WinPE compatibility
- Minimal external runtime requirements
- Straightforward native C++ implementation
- Transparent and inspectable image format

This is not a filesystem-level backup tool.
SBIX operates on raw block devices.

---

# Features

## Backup
- Raw disk imaging
- Sparse zero-block detection
- ZSTD compression
- BLAKE3 chunk hashing
- Recovery metadata
- Resume state support
- High-throughput pipelined architecture

## Restore
- Raw restore to physical disks
- Strict destructive-operation confirmation
- Optional zero-block skip mode
- WinPE-aware safety checks

## Verify
- Full image integrity verification
- Chunk-level validation
- Manifest and footer checks

## Deployment
- Windows deployment helpers
- DISM integration
- Partitioning helpers
- WinRE handling

---

# Performance Design

Recent versions heavily optimized the imaging pipeline:

- Removed synchronous write-through bottlenecks
- Reader → Worker → Ordered Writer pipeline
- Persistent ZSTD compression contexts
- SIMD-enabled BLAKE3
- Larger chunk sizes
- Reduced flush frequency
- Overlapped I/O support
- Reduced console update overhead

The focus is sustained sequential throughput under WinPE and NVMe environments.

---

# Image Format Overview

SBIX images contain:

- Header
- Chunk stream
- Chunk index
- Manifest
- Footer
- Recovery trailer

Chunk metadata includes:
- compression state
- offsets
- sizes
- BLAKE3 digest
- flags

The format prioritizes deterministic validation and corruption detection.

---

# Building

## Requirements

- Windows
- Visual Studio 2022 or newer
- MSVC C++ compiler
- Windows SDK

## Build

Open a Visual Studio Developer Command Prompt:

```bat
build_msvc.bat
```

Expected output:

```text
sectronyx_sbix_v0_1.exe
```

---

# Usage

## Backup

```bat
sectronyx_sbix_v0_1.exe backup \\.\PhysicalDrive0 backup.sbix
```

## Verify

```bat
sectronyx_sbix_v0_1.exe verify backup.sbix
```

## Restore

```bat
sectronyx_sbix_v0_1.exe restore backup.sbix \\.\PhysicalDrive1
```

---

# Safety Notes

This software can permanently destroy data.

Always:
- test restores on non-production systems first
- validate images before restore
- verify target disks carefully
- use WinPE for system disk restore operations

No warranty is provided.

---

# Repository Structure

```text
src/                 Core source code
third_party/         External libraries
tests/               Static validation tests
build_msvc.bat       MSVC build script
```

---

# Third Party Components

- Zstandard (ZSTD)
- BLAKE3

Please review their respective licenses.

---

# Development Status

This project is still under active development.

Interfaces, format details and performance characteristics may change.

---

# License

Add your preferred license here before publishing.
MIT or Apache-2.0 are recommended for open source distribution.

---

# Licensing

## Project License

This repository is licensed under the Apache License 2.0.

See:

```text
LICENSE
```

## Third Party Software

This project includes third-party components:

### Zstandard (ZSTD)
- Copyright Meta Platforms, Inc.
- BSD License

License file:

```text
licenses/LICENSE_ZSTD.txt
```

### BLAKE3
- Licensed under Apache 2.0 OR MIT

License files:

```text
licenses/LICENSE_BLAKE3_APACHE.txt
licenses/LICENSE_BLAKE3_MIT.txt
```

Before publishing publicly, replace the placeholder license summaries with the original upstream license texts from the respective projects.
