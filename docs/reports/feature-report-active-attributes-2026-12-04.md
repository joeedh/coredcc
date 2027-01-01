# Feature report: active attributes, 2026-12-04

- **Reviewed:** the three stages of A3b at `89a26ad`: the
  attachment, the two functions, `core.attribute.setActive` and the names by path (`scene/active_attributes`),
  `resolveGeometryName` and `GeometryBuffers::retarget`, the script functions (`bind/geometry_facades`,
  `bind/ts/geometry.ts`), and their tests.
- **Reviewer:** a fresh agent given the code and the "Active attributes" section of
  [render-geometry.md](../render-geometry.md), not the author's reasoning. It read and ran nothing. Every
  finding was checked against the code before it was acted on. All were right.
- **This file:** a rewrite of the review. Each finding ends with its resolution.
- **Fixes:** in the commit that adds this report.

## Summary
- **What the review didn't question:** no crash, leak or use after free. The command made by hand for a
  write by path is owned rightly on every failure. Inside the history, sequences with `core.block.detach`,
  a delete and its undo, a duplicate, and a snapshot command with this one as its sub-command end in the
  right state. `retarget` loses no fill.
- **What it found:**
  - undo and redo wrote all three names of a block, and so wrote over a name set since with no undo;
  - two ways to break "a block has the attachment exactly while a name is set": a file with no names in
    it, and a name with a NUL, which coredcc itself then saved as no names;
  - the checks before undo and redo could refuse for good where they should give the step up, or refuse a
    redo that would have worked;
  - the script function for restoring names worked on any block, which reopened what refusing a write
    without undo had closed;
  - tests that would have passed with the code wrong, and things the documents promised that nothing
    checks.

## Findings
1. **Undo and redo wrote all three names.** The record kept the block's three names from before and after.
   A host that set a color with `setActiveAttribute` after a UV step lost it at that step's undo, with no
   error, though the header allowed the call. *Fixed:* a record keeps the names it changed, and undo and
   redo write those only.
   - *Tested:* two UV steps, a color set with no undo, then undo and redo.
2. **A check answered FailedPrecondition when the record's Library was gone.** The history then refuses
   that undo every time, and nothing older can be undone. `core.property.set` answers HistoryLost there,
   which gives the step up. *Fixed:* HistoryLost for a Library that is gone; FailedPrecondition only for a
   Context of another document.
3. **`checkRedo` read state that an earlier step of the same redo changes.** With an attachment this build
   couldn't read on the block: one group detaches it and then sets a name. Its undo worked; its redo was
   refused, since every check runs before any step and saw the unread attachment back. *Fixed:* the checks
   ask only whether the document is there. Whether the block is fit is asked when the command first runs.
4. **A folded record could pass through "no attachment".** Two names changed in one gesture, one cleared
   and one set: redo cleared first, so the attachment went and came back, and listeners saw a block with
   no names in between. *Fixed:* names that are set are written before names that are cleared.
   - *Not changed:* a fold compares the block's id and the gesture, not the Library. `core.property.set`
     does the same, and a gesture doesn't span documents.
5. **A payload of three empty names loaded as an attachment.** A first name set on it and undone then
   removed an attachment that was there before the step, and an earlier snapshot step of that block could
   no longer be undone. *Fixed:* `deserialize` and `assign` refuse a payload with no names. The loader
   keeps what it can't read as it is, so such a block's names read empty and can't be set.
   - *Not tested:* it needs a file made by hand.
6. **Set names weren't checked, and a NUL broke three things.** The file format ends a string at a NUL: a
   name starting with one was a name in memory and no names in the file (finding 5, written by coredcc
   itself); a name with one inside was saved cut short; and `retarget` stored it cut short, so a renderer
   saw another name every frame and filled everything every frame. *Fixed:* `setActiveAttribute` refuses a
   name with a NUL. *Tested.*
7. **The last name was cleared before the detach that could fail.** A detach refused (during a sweep) left
   an attachment with no names. *Fixed:* the detach comes first, and a refusal leaves the name.
8. **coredcc does not enforce its reserved member name.** A host can register a data struct that has its own
   `activeAttributes` member, and the host's member hides coredcc's member. The documents said that such a
   struct could not register. *Fixed in the documents:* the documents now say that a host must not declare the
   member, and that no check exists yet. The check belongs with the optional-properties plan's check on
   members that hide a parent's.
9. **Listeners aren't told of the three members when `core.block.detach` takes the attachment off.** They
   are told of `attachments`. Watchers read again either way, since the Library's epoch moves. *Not
   changed; documented.*
10. **coredcc lists the member as writable on data that carries no geometry, but a write to the member fails
    there.** The error gives the reason. *Not changed; documented.*
11. **`retarget`, three small things.**
    - To a name and back before the next update still filled everything. *Fixed:* the buffers remember the
      names of the last fill. *Tested.*
    - An attribute of the block's own could take any other name of the block's own, which the header
      didn't say. *Documented, and tested.*
    - The loop in the document dropped `retarget`'s Status, so two asked names that became one went
      unseen. *Fixed in the document.*
12. **The script `setActiveAttribute` worked on any block.** A write without undo by path is refused
    because a name appearing outside the history can break the undo of earlier steps; this did the same
    for any block, the test app's saved box included. *Fixed:* it is refused for a block of a type that
    coredcc saves, whose names are saved with it. A script host's own objects, which it saves itself, are
    what it is for.
    - *Tested:* refused on the box, allowed on a script's object.
    - *Not changed:* the C++ function works on any block. A C++ host is trusted with the header's rule.
13. **The script functions, three small things.** `activeAttribute(ctx, o, 'UV')` was refused though the
    command spells the role that way; the error for a wrong role listed `tangent` also where it can't be
    set; a Context without a Library was reported as "isn't a block". *Fixed*, and the first is tested.
14. **Documents.**
    - A block type that isn't saved gets a record in the file once it has names, which loads as a
      placeholder. The plan said so and the document didn't. *Fixed.*
    - The error for an attachment that can't be read said "written by a newer coredcc" also for a damaged
      one. *Fixed.*
    - A line of `docs/script-hosts.md` had come loose from its bullet. *Fixed.*
    - The view `activeAttribute` returns ends at a block restore too, not only at a change of names.
      *Fixed in the header.*

## Tests the review asked for
- **Tests that would have passed with the code wrong, now fixed:**
  - *The watcher test.* Watchers compare values and read again at any epoch move, so it passed without
    the notifications. It now also listens for changes, and checks which members are told and when.
  - *The gesture test.* It had no case that mustn't fold. Now: two gestures, a write with no gesture after
    one, and two names in one gesture.
  - *The save test* compared sizes. It now loads the second save and reads the names.
- **Added:** `core.block.detach` of the type between steps of the command, with undo and redo; a deleted
  block coming back with its names; an attachment that can't be read, made with `Library::attachOpaque`,
  which the command and the function refuse and nothing reads.
- **Not added:**
  - A write during an interactive command, and a block snapshot of a block with names. The first reaches
    the setter that is tested; the second needs a block type that carries geometry and can be snapshotted,
    which no test has.
  - The `core.block.duplicate` command. The function it calls is tested.
  - A watcher from a script.
  - A payload with no names (finding 5), and a data struct that hides the member (finding 8).
