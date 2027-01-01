# DCC host integration strategy

This strategy is split by section into the files listed under "Sections" below. Section numbers (§N) still
refer to the numbered headings.

- Status: draft 3. Draft 2 was revised after one pressure test (see "Pressure test record" at the end), and
  draft 3 applies the owner's decisions of 2026-12-01 (§16). Neither revision has been tested again.
  - Spike S3 has run (2026-12-01) and passed. What it found is in §5, §13 and §14.
  - UberTopo's two designs of 2026-12-20, procedural generators and patch surfaces, are fitted in (§7, §14,
    §15, §16). That revision is not pressure-tested either; §7 says which of its statements were checked in
    code.
  - On 2026-12-23 the status of what has been built was brought up to date in §4, §6 to §8 and §12 to §15. No
    decision or order of work changed.
- Date: 2026-12-01.
- Scope: strategy only. The strategy states which repository builds each part and the order of the work. Every step below gets its own plan,
  pressure-tested, in the repository that owns it.
- The new application is **forgedcc**, in `C:\dev\forgedcc` (github.com/joeedh/forgedcc). It is meant to
  replace faberforge eventually.

## Sections

- [1. The request](01-request.md)
- [2. What the repositories have today](02-repositories-today.md)
- [3. The strategy in brief](03-strategy-in-brief.md)
- [4. Division of responsibility](04-division-of-responsibility.md)
- [5. Process architecture](05-process-architecture.md)
- [6. Data model](06-data-model.md)
- [7. UberTopo as the kernel](07-ubertopo-kernel.md)
- [8. Rendering and shading networks](08-rendering-and-shading.md)
- [9. Slang](09-slang.md)
- [10. Agents](10-agents.md)
- [11. Kits](11-kits.md)
- [12. UI on path.ux](12-ui-on-pathux.md)
- [13. Repositories](13-repositories.md)
- [14. Order of work](14-order-of-work.md)
- [15. Risks](15-risks.md)
- [16. Decisions](16-decisions.md)
- [Pressure test record](17-pressure-test-record.md)
