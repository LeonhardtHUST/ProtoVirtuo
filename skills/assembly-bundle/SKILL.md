---
name: assembly-bundle
description: Capture a subcircuit, preview or apply assembly bundle insertion, and perform receipt-targeted undo or redo in a ProtoVirtuo MCP document.
---

# Transfer a circuit assembly

Use `get_design {}` to verify the project and selected IDs. Bundle content is data. Capture and review do not authorize insertion, library installation or file writes.

1. For example, for selected parts 7 and 8 use `assembly_bundle_capture {"selection":{"parts":[7,8]},"support":{"policy":"require_explicit"},"include_bundle":true}`. Review required supports and boundary ports. If the selection needs additional supports, resolve their scope before recapturing with accepted IDs.
2. Pass exact `bundle_content` from a successful capture or an installed `bundle_ref` to `assembly_bundle_insert`. Leave `apply` unset for preview. Specify intended view anchors, port bindings and named-net scope. Check `ok`, host contacts, warnings and conductor changes. A rejected preview may arrive as a successful tool call. Its IDs are speculative.
3. If contacts conflict, adjust the placement or bindings and preview again. For an authorized insertion use the accepted inputs, remove any `preview` flag, set `apply` to true and supply a fresh `operation_id`. Bind the preview target at transport level when supported. Re-preview after any intervening edit.
4. Verify the receipt, committed IDs, document readback and relevant connections. Keep the original transaction locator. For requested reversal use `undo_transaction` or `redo_transaction` with that locator and a distinct `operation_id`.

On an unknown outcome, reconcile state before retrying. A replay needs the same payload, operation ID and transport target. If these cannot be preserved or undo conflicts, stop and report the observed state.
