# Shared canvas: change format and merging (step 1 of #205)

## One change
- itemId: which object
- type: put (add, edit or restore) or remove
- data: the whole object from ProjectSerializer::serializeItem (put only)
- clock: a logical counter, raised past any larger value received
- peerId: a random ID for each running app

## Finding changes
After addAction, undo and redo, compare objects with their last known JSON
and send only the differences.

## Merging
For each itemId, the change with the higher (clock, peerId) wins.
Removed IDs are remembered, so an older edit cannot bring an object back.
Repeated or reordered changes give the same result.

## Rules
- Received changes are not added to local undo and are not sent back.
- If two people edit one object at once, one edit is lost.

## Not in step 1
Networking, layers, stacking order, groups, raster images.

## Open questions
- Is comparing all objects fast enough with 5,000 of them?
- Can deserializeItem keep the original ItemId?
- Do any edits bypass addAction?
- registerItem assigns a new ID if the preferred one is taken. How should
  an incoming edit replace an object while keeping its ID, layer, stacking
  order and local undo? This includes objects parked for undo.
