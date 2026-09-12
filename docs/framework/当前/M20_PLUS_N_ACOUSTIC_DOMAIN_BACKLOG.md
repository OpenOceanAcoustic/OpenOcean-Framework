# M20+N Acoustic Domain Backlog

The acoustic domain remains OpenOcean's first long-term domain package, but concrete physical contracts belong after M20.

## Domain Chain

```text
Source / SL
  -> Environment
  -> Propagation / TL
  -> Noise + Reverberation / NL + RL
  -> Receiver + Array + Directivity / DI
  -> Signal Synthesis
  -> Signal Processing / Detection / Classification / Inversion
  -> Result Stream / Artifact / Visualization
```

## Rules

- Source/SL is not only transmitter; it can include passive target, ship-radiated source, pulse/CW source, measured replay, communication source, or active transmitter.
- Propagation/TL is capability-bearing, not Bellhop-only and not always impulse-response-based.
- Noise and reverberation are first-class contracts.
- Receiver is physical receiving platform/array/sensor/pose/motion/calibration/directivity. DT belongs to detection threshold or downstream detection logic, not receiver naming.
- Environment includes dynamic sea surface, current, 3D T/S/D, sound speed field, bathymetry, seabed, boundary conditions, time variation, quality and AI inversion provenance.
- Concrete payloads are defined by plugins and adapters when algorithms are introduced.

## Deferred Work

- Bellhop/RAM/Kraken/PE wrappers.
- Propagation product adapters and capability descriptors.
- Signal synthesis methods selected by declared product capabilities.
- DOA, beamforming, matched field, inversion, AI provider plugins.
- TCP/UDP/replay/offline file domain providers.
