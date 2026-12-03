# MacroMixer

MacroMixer normally runs two ordinary Macro instances and mixes their selected Routers.
It is registered under **Experimental → MacroMixer**. Declare router names, types
and Input/Output roles in its Inspector; add Macro source folders; choose Mode
(Mix or Morph) and Target and press **Start!**. Duration_ms, Bi Pow, Log Blend and **Stop!**
(finish now) control a fade, and Progress shows it. Each output has its own
type-specific policy and options. **Audio Servers** (Single, Alternate or Alternate, swap shared)
decides which SuperCollider servers a transition's audio runs on (see
*SuperCollider servers* below).

A Target value that arrives through a cable or from a timeline track (Dropdown
or numeric) selects that Macro and starts the transition, as **Start!** would,
with the current Mode, Duration_ms and Bi Pow. It does not start one while a
preset loads, while the node is inactive, or when the mixer is already at,
heading to or queued for that Macro, so a source that resends the same value
does not restart the fade. Choosing Target in the dropdown, a preset recall
and MIDI/OSC only select it. The node tells them apart with the parameter's
`isReceivingFromConnection()` and `isReceivingFromAutomation()`; the timeline
marks each value it writes with `ofxOceanodeAbstractParameter::AutomationWriteScope`.

Backend readiness fences the fade only before it starts. Resource policies
with a private processor (the SuperCollider ScBus bridge) report ready once
the backend acknowledges a rewiring; until then loading stays outside the timed
interpolation and Progress holds at 0. Once the fade runs, a later rebuild (the
destination cables restored at completion, any SC Output rewired elsewhere in
the app) holds the fade where it is: the clock pauses, the controls keep their
values, Progress keeps its value (1 at completion) and promotion waits for the
acknowledgement. The fade never restarts; a morph that rewires a resource cable
used to run a second, empty pass of the whole duration after completing.

The node shows Mode, Target, Progress, Duration_ms, Bi Pow, Log Blend, Audio Servers, Start!, Stop! and
Status, then a **Routers** separator above the router ports. The Inspector has
four sections: **ROUTERS** (the router table with **Load Routers** and **Save
Routers**), **MIX/MORPH POLICIES** (**Default Mix/Morph policies**), **MACROS**
(**+ Add Folder**, **Clear Playback** and the sources) and **STATUS**.

A source is the folder containing a saved Macro's `modules.json`,
`connections.json` and node settings. A library Macro folder or a saved local
`Macro_N` folder can be used. Extra routers remain part of the Macro without
participating in the mix. Every selected router must exist once, with the expected
type. Input routers must have no incoming cable inside the Macro; the outer input
is supplied to both live instances. Output routers may carry constant values.

Execution uses `ofxOceanodeNodeMacro::loadMacroSource()` and the ordinary Macro
container loader, lifecycle hooks, typed cables, updates, draws, snapshot system
and parent transport. Nested Macros, feedback cables, free-running clocks,
registered addon models, dynamic parameters and Portals retain their native
behavior. There is no computational node allowlist, special numeric cable class,
graph sorting or feedback solver. Portals, shared resources, external inputs and
Macro controls have the same shared-state behavior they have in ordinary Macros;
MacroMixer does not make those services private.

Analysis and Refresh inspect files and registration metadata without constructing
source models. They never remove nodes or cables. A mismatching router or external
output rejects the entire source, leaving existing playback intact. Analysis
recurses through local Macro folders and global references resolved through the
normal Macro library. A copied node registry also checks source folders before native
loading/reloading, then guards factories during construction. A forbidden live
edit is rejected before the existing nested Macro is changed. The ordinary host registry remains
unrestricted.

`ofxOceanodeNodeModel::macroMixerBlocker()` supplies a stable reason when a node
cannot run inside a mixer. It is cached during normal registration, before setup.
The existing laser declarations carry over, including Laser Simulator's exclusion.
Legacy fallbacks cover ILDA Projector/Shape, Polylines OSC Sender, SC Output,
SC NRT Recorder, SC MultiTrack Rec, Texture Sender, Display Output, both Texture
Recorders, MIDI output nodes, Artnet/Artnode/E131 Sender, NDI Sender and OSC Sender
nodes. Put final hardware/network outputs after MacroMixer. Input nodes and whole
categories are not banned. Addons with other external outputs should declare the
capability on their models.

### Keeping blocked nodes out of the graph

Analysis reports every blocked node in the source, including nested Macros. When
an import, Refresh, Start! (Mix or Morph) or a preset recall
stops on blocked nodes, a modal asks about each one in turn, for example:
ILDA Debugger 3, its Macro folder and the reason. **Keep out of graph** leaves that saved node out
of this MacroMixer's graphs; **Keep all N out** answers the remaining ones and
**Cancel load** leaves the load stopped, with the running graph intact. Once every
blocked node has been kept out, the stopped import or activation is retried.

A kept-out node is identified by its canonical folder and saved node key
(`ILDA_Debugger_3`). Analysis, morph definitions and native folder loads
(including nested and global Macros and live-morph additions) skip the node and
every cable to or from it. The source folder is not modified. The choices are
saved in `MacroMixerState` as `keptOutNodes`; older states have none and ask
again. Each source's **Kept out** lists its kept-out nodes, including
those in nested Macros; **Restore** includes a node again from the next activation, and you are asked about it again while it still
blocks the mix. Removing a source drops its choices, so adding the folder again
analyses it afresh and asks again; choices another source still uses (a shared
global Macro's folder) stay. The dialog is drawn by `ofxOceanode` with the other
application-level dialogs and waits for any other open popup to close first.

## Morph mode

Set **Mode** to **Morph** to interpolate graph controls instead of mixing the
two graphs' router outputs. It defaults to Mix and is saved with the node; older
presets' Inspector checkbox "Morph macros" and "Duration Ms" load into Mode and
Duration_ms. The mode is captured when Start! is pressed; changing it during
playback affects the next requested transition.
Duration_ms, Bi Pow, Progress and Stop! retain their normal meaning
(Bi Pow zero uses the existing MacroMixer linear curve).

When node types/connection roles and saved non-control configuration match, the
running graph is reused, including compatible changes to control cables and
added or removed nodes, including whole nested Macros. Target control values are read from the saved
files without creating a second graph instance. Buffers retain their
recorded samples/timestamps, clocks keep their phase, and stateful nodes keep
running. Each native update/draw occurs once. Status shows **Morphing live graph**.
This is the same basic behavior as recalling a snapshot on an existing canvas.
Saved outer Macro input-pin values override the nested library/local defaults.

Changed control cables blend at their sink, using live source signals and the
saved fixed value on an unconnected side. Duration and Bi Pow apply to this
blend too. For example, a source-only Phasor → Oscillator → Ranger chain keeps
modulating a common Macro input while its influence fades toward the target's
fixed value. In the reverse direction, the new chain starts running immediately
and its influence grows. Source-only nodes retire at completion; new nodes retain
their target controls. Common buffers and clocks are preserved in both directions.
Temporary cables are removed and ordinary target wiring takes over at completion.

Changed texture connections use an owned GPU surface at the receiving parameter.
For example, changing `Gradient2 -> Texture router` into
`Gradient2 + Image Loader -> Mixer Alpha -> Texture router` blends the live
Gradient2 and Mixer Alpha images while the common graph keeps running. RGBA
Crossfade is the default; the existing router policy registry also supplies
Switch, Screen, Add, Multiply, Difference, Wipe, Noise Dissolve and FadeOut.
Rendering runs only during draw. Internal processing follows native frame order;
a downstream draw-driven node can observe the mixed image on the following frame.

Each source has a collapsible header in the node color (stronger while it
runs) with its index, name and badges (Running, Destination, Queued, Selected)
in the warmest colour of its Details, green when none is orange or red, and refresh (circular arrow),
move up/down and **-** (remove) on the right. Choose the source with Target. Expanded, every source has the same layout.
Paths start at the data folder; hover for the full path.

- The source folder, followed by its problem in orange when it is missing or
  failed its last check.
- **Mix/Morph Policies**: the policies into this source, described below.
- **Details** (Mode Morph): the morph from the running graph into this
  source, as a *preview* or the *last transition* once one was requested. Its
  title is orange when a node is replaced and red when the graph falls back. It lists
  added/removed/replaced nodes, the receiving node/parameter and both endpoints of every
  changed connection with its policy, and every fallback reason, including mixes
  skipped because another incompatibility forced fallback. Red entries come
  first, then orange, then the rest in plan order. A transition's
  Details open with a context line, "From A to B, prepared in N ms": the time
  the Start frame spent aligning and planning the target, staging its added
  nodes and loading its timelines, all before the fade clock starts. A long
  preparation shows as a one-frame stall of the running graph. When the
  routers carry ScBus audio, **Audio servers** says where the audio goes:
  in a preview, whether the destination's audio island can start on a free
  server (or why it stays); in a transition, "audio: server 0 -> 1", or
  "audio: server 0, stays: ..." with the reason (see SuperCollider servers).
- **Morphs from other sources**: the source check's result for each other
  source morphing into this one (*morphs in place*, *node replaced*, *graph
  fallback* or *not checked*), with every fallback and replacement reason.
- **Kept out**: the source's kept-out nodes, each with **Restore** (only when there are any).

Previewing does not construct nodes or alter the running graph. Refresh rereads
edited source files.

A morph in place is refused when the live graph's cables are not the ones it
was activated with. A cable that is off inside a deactivated Macro is not such
a change: every cable of a Macro with Active off is off, as saved, and both
the running graph and the destination may contain deactivated Macros. A cable
switched off in a canvas that runs is one, and the reason names it.

### Source check

Every source is checked against every other, so a morph that would fall back
shows before it is played. Each source in turn is loaded as an origin graph
from its saved files, previewed morphing into every other source (as Details
previews the running graph) and released; it is never updated or drawn and
playback is untouched. Each load stalls a frame, so the check never runs while
any source plays or is requested: it waits for **Clear Playback**. Only three
things request it: loading a preset with the node, adding or removing a source,
and **Check Status** (next to Clear Playback, disabled while a source plays).
Each checks whatever results are missing; Check Status checks everything again. Then
one origin is checked per frame; **Checking sources: N to go** shows the origins
still to load, or **Check waits for Clear Playback** while a source plays.

Changing a source's files (Refresh, or the read every activation makes), a
kept-out choice, the routers or a policy drops the results it affects without
checking again; press **Check Status** to
refresh them. An activation that reads unchanged files keeps the results.

A source's name in the list takes the colour of the worst morph *into* it:
orange when a node is replaced, red when the graph falls back or the source
fails to read. Hover the name to see which origins cause it. A source with a
Global Portal is not checked as an origin, since loading it would publish its
saved value to the running patch.

Changed connections blend with a policy per signal type, with the same option
controls as the Routers section. **Default Mix/Morph policies** sets
the default for every source. Each source's **Mix/Morph Policies**
can override it per type for transitions *into* that source; *Default*
returns a type to the default. A transition A → B uses B's policies, so every
transition into B behaves the same and B → A uses A's. Without a configured
policy, textures use Crossfade and Boolean/dropdown controls Switch. These
policies are independent of the output-router policies, are saved with the
mixer, and edits affect the next transition. Float,
Integer, their vector types, Boolean, Texture and registered value types with a
mixing definition reuse the existing policy implementations. Strings/colors without a registered adapter
retain native control interpolation. Changed **ScBus** connections use private
audio bridges with Linear (default), Equal Power, Switch or FadeOut policies and
the same channel-count, smoothing and threshold options as output routers. An
uncabled endpoint is silence. These connection policies are independent of the
output-router policies; the router continues to publish the live graph result.
Backend policies must provide readiness and retirement support to mix internal
resource connections; policies lacking that lifecycle support report fallback.

Whole local or global nested Macros can be added or removed with their incoming
controls and outgoing control connections. They load through the native Macro
lifecycle, including their child graph and published pins. An added Macro starts
at the beginning; a removed Macro keeps running until completion. Numeric signals
from their outputs blend at the receiving parameter, just as signals from any
other node do. Empty nested Macros saved by the native saver are also accepted.
Existing native update order still applies: a node that calculates during update
can observe an upstream node's value on the following frame.

Inspector settings morph like the node's ports. By default floats, float
vectors and colours glide, while ints, bools and strings switch half way
(inspector ints are often sizes or counts, rebuilt once rather than on every
step). A node changes this per setting with `inspectorMorphHint`: Interpolate
to glide an int, Skip when the node drives it, Structural to keep it as
configuration. Router, Portal and Macro inspectors, and setting types that
cannot blend, stay configuration.

A node whose ports follow its saved state (SuperCollider boxes publish sound
controls as pins) declares them with `morphPins`, and a different set of pins
morphs instead of replacing the node. Before the cables are planned,
`morphPinsBegin` publishes the target's missing pins, so cables into them blend
like any other changed cable. Once no morph cable feeds them, `morphPinsEnd`
removes the pins the target lacks, or, when the morph is cancelled, the ones it
added. A cable leaving a pin the target does not publish ends on the value
`morphPinValue` reads from the target's saved state. Details shows these as
**Node morph**.

A node whose saved configuration cannot morph (Structural Inspector settings,
Macro lifecycle/reference settings or unknown custom-save data, such as a
SuperCollider node's own sound block) is replaced on its own. The running
instance keeps going and retires at completion; the saved one is loaded
natively next to it with its incoming cables, and every cable leaving it
blends where it arrives with the source's **Morph policies into this source**
for that type (a ScBus cable through a private SC bridge). The rest of the
graph keeps morphing in place. Details lists it as **Replaced node**
with the differing setting. If a blend is impossible (for example a changed
cable into a Global Portal), the whole graph falls back as described next.

Added and replaced nodes load their saved settings as a preset recall:
`ofxOceanodeShared::isPresetLoading()` is true while they load, as it is for
a native source load, so recall-time side effects stay off. A SuperCollider
box saved with a Snapshot number keeps its saved sound instead of recalling
that library slot over it (a slot still saved with the old `Env_Mode` would
otherwise switch the added box to Drone). The cables and blends of the morph
are created outside that scope, so backends such as the SC server graph
still react to them.

A morph in place blends what the graph does, not how it is laid out: while it
runs, the kept nodes stay where the origin had them. When it completes, the
graph is the target's in every other respect too. Each node moves to the
position the target saved for it, each canvas takes the target's comments
(nested Macros included), and the Macro holding the graph takes the target's
name, folder, snapshots and description. A cancelled morph changes none of
this.

What a completed morph in place does not change is the numbers of the nodes.
A running node is matched to the target's by the part it plays (its cables,
its router or Portal name), not by its number, so it may play the part of a
node the target's folder numbers differently: the origin's `Ranger 5` can be
the target's `Ranger 4`. The target's timelines name the folder's numbers.
`alignMorphDefinition` therefore notes the folder's key of each such node
(`saved`), and before the target's timelines load the pairs of each canvas
of the graph are registered (`ofxOceanodeTimelineAliases.h`: saved key to
running key, by running canvas id; a Macro's pair renames its canvas level in
a path too). Paths from the root (`findTimelineParameter`,
`getTimelineParameterPath`) are in running names; a timeline's own paths stay
as its folder has them and are translated where they meet the graph
(`toRunning`, `toSaved`). A cancelled morph puts the origin's pairs back with
its timelines, and a graph's pairs go when it does. Two things do not go
through the pairs yet: a Custom GUI panel's widgets, and a timeline track that
places a nested Macro's timeline when that Macro was renumbered.

### Portal buses

A Portal is a shared bus, not a cable: setting one Portal's Value sets every
Portal with the same type, Name and scope. A Local bus the running graph uses
and the target changes is therefore blended as one signal. Changes include a
different saved value, a different cable into a Portal, or the cable moving
to another Portal. One Portal of the bus takes the blend into its Value, as a
changed cable would, with the source's **Morph policies into this source**
for the type, and the bus spreads it:

- From the origin's driver (the source of the cable into the bus's Portal),
  or the live bus value when nothing drives it.
- To the target's driver, or the target's saved value when nothing drives it
  (a knob Portal).
- The origin's cable into the bus is detached for the morph and its source
  feeds the blend; the target's cable is connected natively at completion.
  Cancellation reconnects the origin's cable.
- Added Portals on a live bus load without their saved value and take the
  bus's, so nothing jumps when they start.

Details lists it as **Portal bus** with both ends (`Bus value`, `Saved
value` or the driver's port). The planning runs when a morph is requested
(and once for the cached Details); during the morph each changed bus costs
one blend, like a changed cable, and nothing at all otherwise. A bus whose
drivers are unchanged, or whose saved value equals the live value, adds
nothing. A bus with several cabled Portals is fine while those cables stay
the same; when they change, the graph falls back (`changes drivers with
several cabled Portals`), as it does when the target's Portals on one bus were
saved with different values. Global buses keep the rules below.

A Macro's **Color** and the order of its pins (**RouterSortOrder**) are
cosmetic: a different saved colour or pin order in a nested Macro is
not a configuration change and never makes a morph replace the Macro or fall
back. The running Macro keeps its colour. A library Macro takes its title
from the library, so its saved **Local Name** is ignored the same way; a local
Macro's Local Name is its title and is still compared.

### Nodes that blend their own saved state

Many nodes keep their sound outside the parameter group, in their own saved
block (SuperCollider nodes such as SC polycombBox). They can opt in through
`ofxOceanodeNodeModel`; nodes that don't keep today's behaviour.

- `morphKeys()`: `blended` saved keys the node blends itself, and `ignored`
  saved keys without sound (view sizes, tabs, browser folders). Neither counts
  as a configuration change.
- `morphHint(parameter)` for parameters in the group: `Interpolate` (default),
  `Log` (a float or float vector glides geometrically, equal ratios per step,
  for gains, strengths, radii and rates; a non-positive endpoint glides
  linearly instead), `Switch` (jumps half way), `Skip` (the node drives it, or
  it is not sound) or `Structural` (a different saved value replaces the node,
  for example a voice or channel count). `Log` matters when two controls
  compensate each other: MetaballsV3 `Strength` and Metab Points `Radius
  Min/Max` morph in log space, so the field level (strength times radius
  squared) stays monotonic between a weak field with large radii and a strong
  one with small radii (BLOOBS Init to GEOMETRIC), instead of peaking half way.
  The mixer's **Log Blend** (0 to 1, default 1) scales every `Log` hint for the
  morphs it starts: 1 is the geometric glide, 0 the linear one, and a value
  between them mixes the two, so a show can tune how early the shapes settle.
- `morphCheck(target, reason)`: whether the node can blend into those saved
  settings, without side effects. A refusal replaces just that node, with the
  reason in Details.
- `morphBegin(target)` captures the node's current state as the start;
  `morphApply(t, switched)` runs every frame with the eased progress and
  `switched` from half way; `morphEnd(completed)` either keeps the target or,
  on cancellation, restores the start.

MacroMixer owns the timing (Duration, Bi Pow, Finish, cancellation); the node
owns how its values blend. Details lists such a node as **Node morph**.

SC polycombBox blends its `polyComb*` block (every window control, the
modulation matrix, LFO/envelope/Ext counts and modulated controls' bases)
with its existing snapshot morph: numbers glide (times, rates and frequencies
in log), modes switch half way, its own Snapshot/Morph/Ext controls are left
alone, and published controls are blended with the rest of the sound. Voices
and Channels are Structural, so a change there replaces the polycombBox. Show is
skipped.

SC Mixer Pro blends its `mixerPro` block on the running node: every strip's
level, balance, mute and solo, EQ, the HP, compressor, saturation, echo,
reverb and width inserts, sends, sidechain and the master section. Numbers
glide (frequencies and times in log), switches, modes and routing jump half
way, and published strip controls are blended with the mix rather than by
the control morph. Track, bus, return and channel counts, each strip's
server and Follow Graph Server are Structural, so a change there replaces
the mixer. Names and colours are not sound and are left alone. This is what
lets two audio presets that share their engines morph in place without
running two mixers.

When the running graph cannot be reused, the morph falls back to a crossfade.
A fresh destination Macro is loaded next to the running one and both keep
running. The destination's matching controls start at the captured current
values and morph to their saved values, while every selected Output router
crossfades from the running graph to the destination with its own **Mix
policy** (the Routers table), over the same Duration and Bi Pow. Fatlines fade
by opacity, ScBus outputs mix through the private SC bridge, textures use their
texture policy. The Inspector STATUS shows the specific reason and the Status
output shows `Macro fall`. The current implementation falls back for:

- Changed Router settings (names, bounds, Inspector settings) or Portal
  settings other than the bus (a Portal on another bus is unmatched instead).
  These publish the Macro interface or a shared service and cannot run twice.
- Unmatched Router additions or removals in the source's own container. These
  require reconciliation of the mixer's published interface; routers inside a
  whole newly added Macro load through its native lifecycle, and a Router
  added or removed inside a running nested Macro replaces that Macro (its
  pins change), as a different saved pin does.
- An added Global Portal whose bus is live (a running Portal of the same
  type and Name) when loading it would set that bus: it has an incoming
  cable, or nothing else in the target drives the bus, so its saved value is
  the bus's value. An added Global Portal without a cable joins a live bus
  that the target drives from another, cabled Portal: it loads without its
  saved value and takes the bus's. Local buses blend instead (Portal buses
  above). Other unmatched Portals morph in place like any node: a removed
  Portal runs until completion (the bus keeps its last value), an added one
  on a free bus starts with the morph, its cables blending where they arrive.
- Genuinely changed cables into read-only/calculated or snapshot-excluded
  controls, Global Portals, or resource types without an internal
  connection mixing adapter/backend handoff (such as audio buses and buffer
  references). Changed control cables need compatible native
  source/sink conversions and a saved fixed value for each uncabled endpoint.
  Unsaved/transient numeric inputs are supported when both endpoints have live
  sources; no missing fixed endpoint is invented.
- Live node/cable structure diverging from the activated definition, invalid
  compatibility data, or an unsuccessful staged node/cable preparation.

Changing a node's saved ID alone does not cause fallback. The fallback's
buffers and clocks are fresh and destination wiring applies inside the new
graph from its first frame; the output crossfade hides that start instead of
preserving the continuity of a snapshot on one graph. Running two graphs costs
what ordinary mixing costs, including shared Portal state.

While a graph morphs in place, selected router outputs pass through without
output interpolation. Textures get
a private identity copy so no borrowed texture becomes invalid between update
and draw. Resource processors such as the SC audio bridge remain identity
adapters to preserve graph leases and backend readiness. Matching live graphs
retain their existing resource nodes and routes.

Matching is one-to-one and applies to every model type. Named Router/Portal
interfaces and unique model types anchor matches; matching input/output port
roles propagate those matches through repeated model types. Saved IDs break ties
in otherwise unanchored parts of a graph, but only with evidence: an ordinary
node keeps its same-ID counterpart when at least one of its cables leads to a
matched node on the same ports on both sides, or when neither node has any
cable. A same-ID node whose every neighbour differs (BLOOBS' `Ranger_2`, a
Wave In driver in one preset and a dead-end modulator in another) is a removal
and an addition, so its saved ranges never sweep through the new cables. A
Portal only ever matches a Portal on the same bus (type, Name and scope): a
saved ID reused for another bus is a removal and an addition, never a renamed
Portal, and a same-bus Portal keeps its ID pair even when its driver changes.
Ambiguous unmatched ordinary nodes remain additions/removals rather than being
arbitrarily paired by type alone.

Live node IDs are kept private and stable; target definitions are mapped onto
those instances. A phasor feeding the same oscillator input keeps its native
connection and running phase even if its saved ID changes or is reused for a
new modulation branch. Two phase ramps are not blended for such ID-only changes.
The mapped definition persists through successive morphs and cancellation restores
the previous mapping. Saved sessions still refer to the original source folder.
Local and global nested Macros are matched recursively; their mirrored outer pins
are not morphed twice. Parameter names and value types must match.
Only editable node controls saved by the native preset system and without
incoming connections are included. Calculated outputs, read-only/transient values,
Inspector settings, triggers and unsupported resource types are skipped. Portal
values are not written as controls: a Local bus blends as a whole (Portal
buses above), and a Global one follows the shared Portal service. Router names/bounds remain
the destination's; router Values marked Exclude From Snapshots are also skipped.
Selected outer Input routers and connected nested Macro input pins remain live.

A nested Macro whose `Snapshot` pin is cabled ends on that snapshot, as a native
load of the destination does: its controls glide to the values the destination's
slot holds (its saved pins for anything the slot does not store), not to the
saved pins alone. The control that drives the pin is not interpolated: it keeps
the origin's slot through the morph and takes the destination's at completion,
so no slot in between is recalled and the recall never fights the glide. That
recall, like any recall of a Macro's snapshot (`loadRouterSnapshot`), leaves
alone every router whose pin on the Macro has a cable into it: the pin stays on
what its cable gives, which writes only when its source changes. On a
second graph (no morph in place) the destination's slot is already loaded and
the origin's is never written to it.

Floats, integers and colors interpolate (floats and float vectors with a `Log`
hint in log space); integer values round to the nearest integer. Numeric vectors blend by their type's Mix/Morph policy (by default
Resample / changing length, so vectors of different lengths glide too).
Booleans, strings and dropdown controls switch at halfway through the eased progress.
Non-finite controls are skipped. Unmatched destination controls retain their own
values. Changed cable blending supports these same control types, with native
scalar/vector conversions; registered types use their selected connection policy.
Changed cables into void inputs use the Trigger policies (see Triggers below).
Unsupported resource signals require the fallback crossfade.

During the fallback crossfade the origin keeps its native update/draw and is
released on completion; the destination keeps its live state. In a compatible live graph, completion
reconciles temporary nodes/cables and changes its source reference; common nodes
are never replaced. Missing/invalid sources preserve existing playback. Saving
during a morph restores a fresh destination, as with ordinary output mixing;
intermediate control values and elapsed morph time are not embedded. Older saved
sessions default to ordinary mixing.

## Timelines in sources

A source's timelines play inside the mixer as they do in the preset itself.
Each graph is a guest of the mixer's canvas for the timeline: its canvas id
nests under the mixer's (`MacroMixer/7 / Macro 1`, or `Macro 2 / MacroMixer/7
/ Macro 1` inside a Macro), and the host's timeline walks into it as into any
Macro. Activating a source loads its preset's own timelines (`timeline.json`:
the root canvas's become the source Macro's) and, recursively, those of the
Macros inside it (each one's `sequence.json`), through the ordinary Macro
preset load.

- A **free** timeline set to **Play on load** starts from its beginning when
  its graph starts: at activation, and for a morph destination when the morph
  begins (the fallback crossfade loads a second graph; a morph in place loads
  the destination's timelines into the running graph at that moment, and the
  origin's come back if the morph rolls back). One without Play on load is
  loaded stopped, as after a preset load.
- A timeline **linked to the global transport** follows the global transport
  of the preset hosting the mixer: it plays, stops and seeks with it.
- A control the destination's timeline drives follows that timeline rather
  than the control morph. During a morph in place, each value the timeline
  writes blends from the value the control had when the morph began, so the
  control glides onto the timeline. It lands exactly on the timeline at
  completion while a clip is still writing it. If the clip ends during the
  morph, the control holds the partial blend, as any control holds its value
  between clips. This applies whether or not the control also has a cable (a
  timeline over a cable). A changed cable follows the timeline too: when the
  origin cables an input that the destination leaves uncabled and drives from
  its timeline (a lane or a Project Track), the cable's blend ends on the
  values the timeline writes, not on the value saved with the node. A preset
  saved with its playhead away from the start holds another value there, and
  the input would otherwise glide to it and step onto the timeline when the
  morph completes. Until the timeline's first write, and wherever no timeline
  drives the input, the blend ends on the saved value as before. (The blend
  then sets the input itself instead of through a cable, which a Project Track
  would leave alone: `MorphSignal::follow`.) Only continuous writes blend: numbers and numeric
  vectors from Curve, Number, Multi Value and Multi Slider lanes. Gates,
  notes, switches, dropdowns and other discrete controls follow the timeline
  at once, and so do scheduled SuperCollider paths, whose backend already has
  the timeline's value. Nodes the morph adds or replaces start on the
  timeline's own values. Only timelines the morph loads take part. A timeline
  that keeps playing through the morph, such as the host's, is not blended.
  The parameter carries the blend as an automation filter
  (`ofxOceanodeParameter<T>::setAutomationFilter`), which the timeline applies
  before it writes.
- The timelines stop with their graph: when it is released at the end of a
  transition, on Clear Playback or when the source is removed.

The Timeline window lists these canvases with the others, named after the
source, so a running source's timeline can be watched or edited while it
plays; edits are not written back to the source folder. Tick a timeline under
the source's **Windows** to open it in a window of its own whenever the source
plays (see Source windows).

## Scenes: played by a timeline

Besides requests (the node's Start), the engine can be told every frame what
should be live: `MacroMixerRuntime::present(MacroMixerScene)`. A scene names an
origin source, optionally a target, the progress into their transition (any
direction), Mix or Morph, Log Blend, and that transition's own morph policies
and router mix overrides. The Timeline addon's Macro Morphing Track drives the
engine this way from its playhead.

- Presenting the same scene only moves the progress. A scene has no clock:
  nothing completes by itself.
- When the scene changes, the engine keeps the graphs it can reuse, commits a
  destination that became the origin, cancels one the scene left behind, and
  builds what is missing. An empty scene releases playback.
- While scene-driven, `request()` is refused; `clear()` returns to requests.
- Failures never throw: the source is remembered in `sceneFailed` and not
  loaded again until the scene stops naming it; `sceneReady()` and
  `sceneStatus()` report.
- `inPlace` asks a Morph to reuse the origin's graph, as a request's morph
  does (`prepareMorphInPlace`). It is tried when the target is not live yet;
  the scene moving on to the target commits it, anything else rolls it back.
  When the sources do not allow it, or the target is already live, the morph
  runs on two graphs and `sceneInPlaceNote()` says why.
- `upcoming`, in a scene of one source, names the source a Morph in place
  will soon go to. The engine prepares that morph ahead on the origin's
  graph, about 4 ms per `present` (`Graph::beginMorphAhead`,
  `continueMorphAhead`): the target is aligned on another thread (it reads
  only the two definitions), the live graph is read against it and its added
  nodes are created a few each frame, its changed cables are blended and held
  on the origin's side, as a morph at 0, and the automation extension is
  asked to read the target's timelines (`prepareMacroPreset`). A graph whose
  nodes change by themselves meanwhile ends the preparation
  (`MorphTargetRead::unchanged`). The engine is not transitioning meanwhile
  (`preparingAheadID()` names the source). When the scene then names that
  target with `inPlace`, only what belongs to that instant is left
  (`startMorphAhead`: the controls whose running value is not the target's,
  the target's timelines). When the scene names it as origin instead (no
  overlap: a hard switch, a loop's wrap), the morph starts at its end
  (`atOnce`: nothing glides, no timeline blend): the update after that call
  gives the controls the destination's values and the next call commits it,
  so two frames share the work. The running graph becomes that source, its
  kept nodes running on, and no graph is built. Any other
  scene, other policies or Log Blend, or the target's files read again roll
  the staged edits back. A preparation that fails is dropped and the overlap
  tries again, as without it.
- Edits the engine refuses during a transition (routers, imports, policies)
  are the caller's to sequence: present a one-source scene first.

The node's inspector panels are in `MacroMixerGui` and its router ports in
`MacroMixerPorts`, shared with the Timeline addon (its routers window and the
Timeline node's `ROUTERS` ports).

The automation extension has a `draw()` hook, called on the owning container
before its nodes draw; the Timeline addon draws its engines there. Through
`forEachClockedGuest()` it hands the time system the canvases of its live
graphs, so their phasors and time generators advance (no node reaches them). Through
`unsavedExternalWork()` and `saveExternalWork()` it names, for the presets
controller's "Save changes?" dialog, the work it keeps outside the preset (the
track's sources edited in place) and writes it on request.

A container remembers the nodes a registry filter kept out of its load
(`skippedModules`, `skippedNodeFiles`, `skippedConnections`) and writes them
back as they were when it is saved, so a source's graph can be saved to its
folder without losing its kept-out nodes.

## Triggers (void routers)

A router of type **Trigger** selects a void router (`Router v`, port `Val`).
Triggers are events, not values, so they are never interpolated. During a
transition each policy decides which events pass:

| Policy | During the transition |
| --- | --- |
| **Switch** (default) | A's events below Threshold, B's from Threshold on. Threshold 0 hands over to B at once, 1 keeps A until the end. |
| **Merge** | Events from A and from B. |
| **Mute during transition** | None, from the moment B exists until completion. |
| **Density** | Each A event passes with probability 1 − progress, each B event with probability progress. Deterministic for a given Seed. |

Rules shared by every policy:

- Changing progress, starting, finishing, cancelling, promoting B or rewiring
  never fires a trigger by itself. Triggers a graph fires while it loads are
  ignored.
- A missing graph or cable contributes no events. At rest only the running
  graph's events pass.
- Progress is the eased (Bi Pow) progress, as for the other Switch policies.
  Unlike value policies, the first transition frame already uses the policy, so
  Mute and Switch at 0 apply as soon as B exists.
- Events are counted per frame. Merge and Density pass the larger of A's and
  B's counts, so a beat that reaches both graphs in the same frame (a shared
  clock, an outer Input trigger) passes once, while either graph alone still
  passes. Two independent events in the same frame also collapse into one; the
  mixer cannot tell them apart.

Output routers latch the events their graph fires during update. MacroMixer
publishes them once, after the frame's mix, on its own void output; events
fired during draw are published on the next update. A held (failed) frame
publishes nothing and keeps its events for the next mixed frame. Input
routers forward an outer trigger to every live graph as it arrives, like a
native Macro pin.

In Morph mode a changed cable into a void input (an added, removed or
re-routed trigger source) no longer forces fallback. Its events pass as they
happen, inside the graph's update, with the source's Trigger policy. The
policy runs per frame on each side's count, so the result matches the router
policies above. At completion the native destination cable takes over.

## Source windows

A source's **Windows** list holds three kinds of window, nested Macros'
included:

- **Node windows**: nodes that draw their own window, such as the SC
  instrument editors (`getWindowTitle()`/`getWindowToggle()` on
  `ofxOceanodeNodeModel`), listed by node name.
- **Custom GUI panels** (`Custom GUI: BLOOBS`): the panels saved in the
  source's `custom_guis.json` (and its nested Macros'), listed by panel name.
  Two panels with one name in one canvas open and close together.
- **Timelines** (`Timeline: Timeline 1`): each timeline of the source (see
  Timelines in sources), opened as a window of the host's Timeline.

A source's `layout.json` never applies inside MacroMixer, and what the source
saved is ignored: a node's **Show** and a panel's open state alike, so every
window of a source graph starts closed.

- Each source lists its windows under **Windows** while it plays; tick one to
  open it. Choices are kept per source, saved with the mixer state, and
  survive Clear Playback; removing the source forgets them.
- Only playing sources show their windows. During a transition, in place or
  in Mix mode, both sources show the windows ticked for them, so both
  instruments can be watched while both sound; the origin's close when the
  transition completes (or the destination's, when it is cancelled). In place
  the one graph plays both: a window belongs to the destination unless only
  the origin ticked it, so the windows that stay keep their name. A morph in
  place loads the destination's panels and timelines as it begins (the
  origin's come back if it rolls back). Closing one with its close button
  during the transition unticks it for its graph's source (in place, for both
  sources). The window's Show is never morphed.
- Closing a window with its own close button unticks it. Writes to Show during
  update (a snapshot recall, a native reload, Mixer Pro's or the timeline's
  "go to window") are undone, so windows of a source open only from MacroMixer.
  Opening a source's timeline from the Timeline window itself does not tick it:
  the next frame closes it again.
- Inside MacroMixer a window is named after its source, plus the nested Macro
  path: "AnalogBox 1 (1--BLODEV_1)", "BLOOBS (2--BLOOBS_Symetric)",
  "Timeline: Timeline 1 (2--BLOOBS_Symetric)". Its ImGui id is keyed on that
  name, never on the graph's canvas id, so it never shares a window with the
  patch's own and docking in the mixer's preset layout finds it again across
  activations and sessions. A source's timeline windows are never saved in the
  host preset's `timeline.json`; the mixer opens them again.
- The windows go with their graph: when it is released at the end of a
  transition, on Clear Playback, when the source is removed or the node is
  deactivated or deleted.

## Types and addon registration

Built-ins retain Float, Float Vector, Integer, Integer Vector, Boolean and Texture
policies, including vector resampling, whole-value Switch, and the existing GPU
transition modes. The default vector policy, Resample / changing length, blends
the length too: both ends are resampled to a length that moves from the origin's
to the destination's, so a vector that grows or shrinks glides instead of
switching. Index / zero fill blends index by index; a 1-value vector counts as
that value at every index, as nodes read it, and only missing indices of longer
vectors are filled with zero. Float and Integer Vectors blend up to 65536 values
(`MacroMixerMixing::maxVectorSize`), which leaves room for live point streams
such as contour outlines. A longer live vector on a router or a changed cable
stops the transition with an error naming its length. `registerType<T>(name, defaultValue, MacroMixerMixing::Definition<T>)`
adds a custom value adapter and default policy at the existing type registration.
Additional policies use `MacroMixerMixing::registry()`; nodes need no extra list.

VectorGraphics registers Fatline Vector opacity and Switch policies.
SuperCollider registers ScBus policies with a private bridge per output. Its final
SC Outputs stay outside the source Macro and decide which servers can play the
mixer; with several, **Audio Servers** places each graph on one of them (see
SuperCollider servers below). The bridge retains the existing SynthDef loading/rebuild acknowledgements and graph
leases. Internal ScBus morphs wait for required SynthDefs and the routing
`/synced` before starting their timed interpolation. Matching synths and their
buses remain in place. Completion restores the native destination cables;
cancellation restores the origin cables. Departing nodes and temporary bridges
remain owned until every involved server acknowledges that final routing. A
resource-allocation failure restores the origin wiring and reports the failure.
Renamed helpers live in the addon's `data/Supercollider/Synthdefs/Defaults/macromixer`
and can be rebuilt with `synthdefs/macromixer/build.scd`.

### SuperCollider servers

The SuperCollider controller boots up to three scsynth servers, all playing
into the same audio device. A server's graph is whatever its SC Output nodes
pull upstream. With one server, every transition builds the destination's
audio on the server that is playing the origin: it allocates buses, loads
SynthDefs, creates and orders the new synths and runs both graphs until the
fade completes, which glitches the playing audio. **Audio Servers** (saved
with the node; Single, Alternate or Alternate, swap shared; default Alternate) puts the incoming
audio on a server that is not playing instead. A morph in place that keeps
audio nodes (two presets sharing their engines) stays on its server and
morphs their sound; a third choice, **Alternate, swap shared**, replaces such
kept nodes so the island always moves (see *Morph in place* below).

**The patch needs one SC Output per server**, each fed by the mixer's ScBus
output (Server 0, Server 1, and Server 2 if it is booted). A server without
one never plays the mixer, and Alternate behaves as Single while only one
server plays it. An SC Output whose server has no graph assigned only runs
the mixer's bridge with silent inputs, which costs nothing.

How it plays:

- At rest the graph runs on one server: the first server whose graph walk
  reaches the mixer's bridge takes it, and the others run only the bridge.
  (Without Audio Servers, two SC Outputs fed by the mixer each ran the whole
  graph, doubling it.) If that server's SC Output is disconnected or moved,
  the next server to walk the bridge takes the graph.
- During a transition the bridge gives each of its inputs a server: the
  origin (input A) stays on its server, the destination (input B) gets the
  allocated one. Each server builds only its side. The bridge synth runs on
  both, with the other input on the silent bus, and applies its own side's
  gain; the device sums the two, so Linear, Equal Power, FadeOut and Switch
  keep their meaning. Nothing is routed between scsynth processes (that
  would need a loopback device): only gains change. The playing server
  rewires its bridge but never builds the destination's synths.
- At completion the origin's server frees its graph, since its nodes left
  the walk, and is free again. The destination's server is the mixer's
  audio server now, so the next transition alternates.

Allocation (`MacroMixerServerAllocator` in the SuperCollider addon), in order:

1. The origin keeps its server; a playing graph never moves.
2. The destination gets a server whose SC Output plays the mixer and that
   runs no graph (only mixer bridges and Outputs), preferring one that has
   finished loading its SynthDefs, then the lowest average CPU
   (`ofxSCServer::getAvgCPU()`).
3. Otherwise the busy server with the lowest average CPU, other than the
   origin's.
4. With Audio Servers on Single, a single-server source (below) or no other
   server playing the mixer, the destination joins the origin's server, as
   with one server.

**Morph in place.** A changed ScBus cable blends through a bridge inside the
running graph. Its new side starts on another server only when every changed
ScBus cable of the morph replaces its audio island wholesale: the cable feeds
a top-level Router with nothing after it, every audio node upstream of the
target's side is added and every audio node upstream of the origin's side is
removed. Audio nodes are SC nodes, the ScBus Router and Portal, and nested
Macros holding one; control cables (a Ranger, a Portal, an envelope into a
Gate) are not followed, since they never pull audio. BLOOBS Init to
2_CELLS_AUDIO qualifies: the SC analogBox is removed and the Macro holding
the audio engines is added. The playing server then only inserts the
internal bridge in front of its analogBox; the added nodes are built on the
other server. At completion the graph moves to that server before the
native cable is restored (the rebuilds are coalesced to the next update), so
the playing server never builds the island and the island's synths stay
where they are. A node kept on both sides would have to run on two servers
and be rebuilt at completion, so then the morph keeps one server, with the
reason in Details ("SC_Tone_1 is shared by both sides"), and the kept
nodes morph their sound there. This is the sound-morph case: in BLOOBS
2_CELLS_AUDIO ↔ 2_GHOSTS_BIONIC_AUDIO the engines, the Mixer Pro and the
audio Macro match, so only the box that differs runs twice during the fade.
Keep what matches really matching (the same Macro kind, Follow Graph Server
on in both), since every replaced node runs twice on that server. With
**Alternate, swap shared** such a kept node is replaced instead (Details:
"audio island is shared by both sides … swapped wholesale"), so the island
always moves to a free server and the audio crossfades between the two
islands rather than morphing: the choice when a preset alone loads a server
heavily. A shared node the morph cannot replace on its own (inside a nested
Macro, a Router feeding other nodes) keeps one server either way.

What stays on one server:

- A mixer with an ScBus **Input** router: its outer source would run on both
  servers.
- A source holding an ScBus Portal (it shares audio with the rest of the
  patch), or an SC Mixer Pro whose strips name several servers (each `Out
  Sn` carries one server's mix).
- A source is **pinned** to a server when its nodes can play only there: SC
  nodes saved with a **Server** (SC FFT HD, Buffer Allocator, A2k and the
  other analysis nodes), and an SC Mixer Pro without **Follow Graph Server**
  (Inspector) whose strips all name one server, since such a Mixer Pro
  builds no strips on any other server and its output stays silent there.
  The incoming side goes to the pinned server when an SC Output there plays
  the mixer, even with Audio Servers on Single (the running graph may sit on
  another server after an earlier Alternate transition); nodes naming two
  servers keep the source single. The reason shows in Details. When a morph
  in place cannot move its audio island (a kept SC node) and the running
  graph plays on another server than the pin, the morph would be silent
  there, so the graph falls back and the second graph starts on the pinned
  server ("plays only on server 0 while the running graph plays on another
  server").
- With Follow Graph Server on and every strip on one server, a Mixer Pro's
  strips play on whichever server builds the graph, writing the output of
  their own server index (`Out S1` for strips on S1), so the source moves
  like any other; keep the cable on that output. BLOOBS 2_CELLS_AUDIO
  (`Macro_12`) and 2_GHOSTS_BIONIC_AUDIO (`Macro_7`) need it switched on
  and saved to alternate; with it on in only one of them, every transition
  between the two lands on server 0.
- Trigger and Texture policies are unaffected; a MacroMixer inside a source
  is reached only on its graph's server, so it stays where its graph is.
- With Single, a graph that was never placed runs exactly as before; a
  graph placed while Alternate was on stays on its server unless the
  target is pinned elsewhere.

**SynthDefs.** A free server may never have loaded what the destination
needs, and its first rebuild would wait for `/d_loadDir` and `/sync` with the
fade held at 0. Importing a source therefore loads, on every server, the
SynthDef folders of its saved SC SynthDef nodes (`SC <name>*`). With *Load
Synthdefs On Preset* off (the default) every data-folder SynthDef is loaded
on every server at boot anyway. SampleBox and DrumKitBox choose their folder
from their settings and still load it when first built. When the chosen
server is still loading, the transition says "loading SynthDefs on server N"
and the fade waits as before.

**Clock.** All servers open the same CoreAudio device, so they run on one
hardware clock: no drift, and at most one hardware buffer of constant offset
between them. The crossfade stays coherent for an equal-power sum; nothing
compensates for it. An NRT render already runs every server as its own
scsynth job and sums the files.

Core never includes SuperCollider headers. Every graph owns a
`MacroMixerMixing::Placement` (its server, the incoming island's server during
a morph in place, and what the runtime decided for the incoming side), which
the runtime stamps on the ScBus values it reads and which moves with the
graph. The addon registers `MacroMixerMixing::PlacementHooks` for ScBus
(`carries`, `pin`, `preload`, `name`); its bridge reads the placements,
allocates the server and scopes its inputs per server, as SC Mixer Pro scopes
its tracks.

## Persistence and editing

The **Load Routers** and **Save Routers** buttons below the router table open file dialogs in
`data/routergroups` (created if needed). Router group JSON files store the ordered
router IDs, names, types, Input/Output roles, mixing policies and policy options.
They do not include Macro folders, playback or current input values. Load replaces
the selected router list after validation, retaining matching local ports and
cables. Existing interface restrictions still apply when Macros are imported;
invalid or incompatible files leave the current list intact.

Loading a preset or pasting a MacroMixer reads every source folder (analysis
only, no nodes are created) before playback starts. A source that fails shows
its reason in orange under its folder; it never stops the others or opens the blocked-node
dialog, which still appears when Start! activates that source.

The **Status** text output is one short, coloured word. During a morph it
describes that morph; otherwise, in Morph mode, the next morph into Target.
On the node and in the Inspector its colour is raised to the warmest Details
of the running, destination, queued and selected sources, so a finished
transition that replaced a node keeps the word orange while that source runs.

| Status | Colour | Meaning |
|---|---|---|
| `Ok` | green | Nothing falls back, or Mode is Mix |
| `Node fall` | orange | A node is replaced (see the source's Details) |
| `Macro fall` | red | The whole graph falls back to the output crossfade |
| `Error` / `Blocked` | red | An error, a failing Target, or a blocked node waiting in the dialog |
| `No sources` | grey | No Macro folders added |

The Inspector **STATUS** section starts with the same word, then the full text:
what runs, the destination and queue, the server move of a transition
("audio: server 0 -> 1"), how many sources passed their last check, and any
error.

Save/clipboard stores `MacroMixerState` version 1: router definitions, policies,
inputs, ordered Macro source references, selection, destination and optional
`morphPolicies` settings per connection type, both mixer-wide and on each Macro
entry. Older v1 states default to the type's usual policy (Texture Crossfade) and
have no per-source policies. Source folders and kept-out node folders inside the
data folder are saved relative to it (`Presets/BLOOBS_MACAU/12--Bloobs_9`) and
resolved against the current data folder on load; folders outside it stay
absolute, and older absolute paths still load. Reload creates
ports before external cables and starts a fresh native destination instance.
Resource input addresses are never saved; reconnect them after reload.
Save during a fade restores its destination. Each activation reads the source
again, including a transition back to the same source, unless none of the
files it was last read from has changed (their modification times are
compared; **Refresh** always reads). Missing/invalid sources
leave already running instances intact; a fresh reload needs the original files.
Refresh checks edits without replacing a running instance.

Removing a router automatically disconnects its outer cables and removes its
Scope, Timeline and Custom GUI references. Other selected routers and imported
Macros remain; source graphs keep their internal routers. Removing the last
selected router clears playback. Removing a Macro that is running, is a fade
destination or is queued automatically clears playback before removing its list
entry. Other imported Macros and their source folders remain available.

Top-level source instances are loaded as local in-memory Macros. They do not
subscribe to global library replacements; use Refresh/Start! to apply edits.
Nested global Macros retain ordinary library behavior. Native loading and resets
retain ordinary Macro transport semantics. Shared-service behavior and the cost
of running both Macros must be considered when designing a source.

The PresetMixer node, capture format and saved experimental PresetMixer sessions
are not automatically migrated. The full development is preserved on the archive
branches listed in `macro-mixer-migration-audit.md`.

## Validation

- `python3 tests/macro_mixer_regression.py`: ASan/UBSan, production native Macro
  loading, selected/extra routers, nested macros, feedback, rejection without
  construction, private registry guards, transitions, missing sources, save/load,
  outer cable restoration, router group file round-trips/validation,
  automatic router/Macro removal cleanup and independent
  clipboard instances. Blocked nodes are reported individually; kept-out nodes
  and their cables are absent from definitions, activation and native reloads,
  the choices persist, a blocked activation resumes once every node is
  answered, and Cancel/Restore behave as described above.
- `python3 tests/macro_mixer_trigger_regression.py`: Trigger policies and
  options, Mix-mode void router outputs per frame (Switch thresholds, Merge
  with shared and distinct beats, Mute), outer Input triggers reaching both
  graphs once, the node publishing each event once across update/draw, and
  in-place morphs of a changed void cable without fallback.
- `python3 tests/macro_mixer_bus_fence_regression.py`: a mock resource policy
  with a private bridge that waits for backend acknowledgement: loading fenced
  before the fade starts, a replaced node's completion holding Progress at 1
  until the restored cable is acknowledged (no second pass), a rebuild during
  the fade pausing it, and Stop! during a hold completing on acknowledgement.
- `python3 tests/macro_mixer_portal_morph_regression.py`: unmatched Portals
  (removed, and added on a free bus) morph in place with their cables blending;
  an uncabled Portal joins a driven live bus without publishing its saved
  value; Local buses blend a knob's saved value, an added knob on a live bus,
  a changed driver and a driver moved to an added Portal, end at the target's
  native wiring and cancel back to the origin's cable; several changing
  drivers fall back.
- `python3 tests/macro_mixer_windows_regression.py`: node windows start closed
  despite a saved Show, open per source, show for both sources during a
  transition in place and in Mix mode until the origin's close at completion,
  adopt a close from the window but not an update-time write, and persist with
  the mixer state.
- `python3 tests/macro_mixer_numeric_policies_regression.py`: numeric/Boolean
  policy rounding, endpoints, unequal vector sizes and option validation.
- `python3 tests/macro_mixer_morph_regression.py`: native nonlinear graph
  calculations, current-value capture, matching/missing/nested nodes, discrete,
  vector and color controls, live inputs, paused origin execution, Bi Pow,
  queued mode changes, finish, missing sources and preset/clipboard persistence.
  Also covers live modulation cable changes and node additions/removals in both
  directions, eased live signals, topology rollback, matching graph reuse without
  construction, native Buffer histories/timestamps, HeaderPro samples, phasor phase, nested pin overrides,
  Portal values, calculated output flags and configuration fallback. It also
  covers renamed IDs across nested Macro/Router/Buffer/Header nodes, swapped
  same-type roles, repeated clock-role changes, unsaved Phase continuity,
  save/restore and fallback value capture across renamed paths. Fallbacks keep
  the origin running and crossfade outputs with the router policy. A changed
  node configuration replaces only that node (nested HeaderPro, a probe with
  blended output) while Router changes still fall back. A mock node that blends
  its own hidden state covers the node morph hooks: ignored keys, Skip, Switch
  and Structural hints, a refused check and cancellation; its replacement loads
  as a preset recall (`isPresetLoading()`), keeping its saved state. Whole local,
  global and empty nested Macro additions/removals cover incoming controls,
  connected live outputs, native destruction, cancellation, failed preparation,
  alias collisions and repeated transitions. Different live sources driving an
  unsaved numeric sink are also covered. Source previews, retained fallback
  details, shared registry policy selection/options, per-source policy overrides
  driving a transition, rejected edits during fades, transactional policy
  validation and old/new preset persistence are checked.
- `python3 tests/macro_mixer_fatline_regression.py`: production Fatline adapters,
  opacity, Switch, native graphs, changed internal Fatline connections using the
  registered opacity/Switch policies, persistence and Macro embedding/copying.
- `python3 tests/macro_mixer_texture_regression.py`: real macOS CGL pixels,
  production texture nodes and policies, internal changed-cable GPU blending into
  routers and processing nodes, live input pixels, cancellation/native cable
  restoration, reverse retirement, saved connection policies, alpha/HDR/dimensions, input events and
  independent buffers after save/load and Macro/clipboard copies.
  Also verifies graph morph colors/dimensions, output-policy bypass and owned
  texture lifetime during completion and mode changes. Hardware GL exercises
  two active Mixer Alpha layers; the headless software renderer uses its native
  single-layer path because Apple's software driver aborts in the existing full
  composite shader. Connection policy shaders and their pixels are tested in
  both cases; windowed host visual verification remains separate.
- `python3 tests/macro_mixer_sc_regression.py`: production SC traversal, server
  graph manager, Output and bridge with a captured-command server adapter.
  Includes control morphing, destination-only output bridge gains, changed
  internal ScBus routing with all four policies, silence endpoints, stable common
  synths/buses, SynthDef and routing readiness, allocation rollback, cancellation,
  stale acknowledgements, two-server retirement, offline-capture cleanup,
  return to ordinary output mixing, replacing a single SC node whose saved
  settings differ, and the fallback crossfade of a morph that cannot reuse the
  running graph. Audio Servers: the allocator rules and placement hooks
  (pins, single sources, SC Mixer Pro with and without Follow Graph Server,
  string-saved Server values), a graph at rest on one of two servers, a morph in
  place building its new audio island on the free server only (the origin's
  synths and buses untouched, each bridge copy hearing one side) and keeping
  it there at completion, alternating back, a shared node keeping the morph
  on one server with its reason, and fallback/Mix crossfades across servers
  that free the origin's server at completion and alternate. It needs a
  SuperCollider addon with the MacroMixer routing fences
  (`serverManager::requestMixerRouting`) and the server allocator.
- `python3 tests/macro_mixer_polycomb_regression.py`: production SC polycombBox,
  without a server, morphing its hidden sound on the running node: linear and
  log glides, a mode switching half way, Snapshot kept, cancellation, a
  Channels change replacing the node, and the replacement keeping its saved
  sound (Drone off) although its Snapshot number names a legacy drone slot of
  the library. Needs the SuperCollider, ofxSuperCollider and ofxOsc addons;
  builds as C++20.
- `python3 tests/macro_mixer_sc_audio_regression.py`: actual offline SuperCollider
  render of the renamed SynthDefs, without opening an audio device. Two
  separate renders, one per server, each hearing one side of the bridge,
  must sum to the single-server crossfade.

The C++ tests need the sibling openFrameworks and addon sources/libraries. Native
windowed-host interaction, actual Syphon publishers, DAC/MIDI hardware, live audio
and multi-server listening remain separate acceptance checks. Regenerate the host
project so it includes the renamed/new `.cpp` files and removes PresetMixer ones;
copy the updated SuperCollider data before testing audio.
