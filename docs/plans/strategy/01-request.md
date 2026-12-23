## 1. The request
A basic DCC application that agents use to build 3D models, with:
- UberTopo as the modeling kernel, in float, double and exact coordinates;
- a rendering engine with a basic PBR renderer, and shading networks;
- datablocks with schema-based serialization, schemas embedded in files, and support for drivers, animation
  and custom data;
- UX through path.ux, and agents working through the TS bindings;
- an addon system that keeps unrelated workflows (a game level editor, a test-environment tool for drone
  defense, an agentic modeling tool) out of each other's frontends;
- a division of responsibility that still lets coredcc embed in other hosts, Unreal first.

First priority: the data structures, the renderer, shading networks and UberTopo, which is what a test of
agent-driven modeling needs.
