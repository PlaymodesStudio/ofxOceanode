# Modulation Matrix

The **Modulation Matrix** node (Generators) brings the Box synths' routing
matrix to any Oceanode patch: LFOs, envelopes and other sources, each routed
with a signed amount onto any numeric parameter. It is a core feature, computed
on the CPU, with no SuperCollider dependency. The Boxes' own `scModulation` is a
separate implementation and is not used or changed by it.

## Using it

1. Add a **Modulation Matrix** node to the canvas.
2. Right-click a parameter anywhere in that canvas (or in a Macro inside it)
   and choose **Modulate with Modulation Matrix N**. Pick an existing source,
   or **New LFO / Envelope / Velocity / Random / External / Voice spread / Ramp** to
   create one and route it in one step. A route starts at amount +0.50;
   choosing a routed source again sets it to zero.
3. Tick **Show** on the node to open the editor and adjust sources and amounts.

The **Modulate with** entries only exist while at least one Modulation Matrix
node does. With several matrices, each has its own submenu. They are offered
for float and int parameters and their vectors; not for dropdowns, booleans,
read-only pins, pins a node writes itself, or the matrix's own parameters.

### The node

| Pin | Purpose |
| --- | --- |
| **Gate** | Note gates, one per voice, 0..1. Above zero opens the note; the level is its velocity. Drives the envelopes, Velocity and Random. A source with more voices than the Gate has values uses the last one for the rest. |
| **Ext 1..4** | Any -1..1 signal, for External sources. |
| **Show** | Opens the editor window. |
| *Source* **Out** | Optional output pin per source (see Sources). |

**Time Source** (Inspector) chooses the transport that Sync and Transport LFOs
and beat-timed envelopes follow: Auto, Clock, or a registered timeline.

### The editor

The editor is an ordinary dockable window named after the node (prefixed with
its Macro when it is inside one). Its toggle is called `Show`, so the Window
menu and layouts treat it like every other node window (`docs/layouts.md`).

**Sources** tab: buttons add a source, each source is a foldable card, and
**Remove source** deletes it together with its routes. Every source has its own
**Voices**: how many values it produces (an Ext source is as wide as its
input). There is no node-wide voice count.

| Source | Value | Controls |
| --- | --- | --- |
| **LFO** (up to 8) | 0..1 | The Box synths' LFO: see *The LFO* below |
| **Env** (up to 4) | 0..1 | Attack, Decay, Sustain, Release, Curve, Velocity tracking, Times in beats |
| **Velocity** | 0..1 | The Gate level of each note, held until the next one |
| **Random** | 0..1 | A new value per note; Seed makes it repeat |
| **Ext** (up to 4) | -1..1 | Which Ext input it reads |
| **Voice** | 0..1 across the voices | Spreads the voices around the value |
| **Ramp** (up to 8) | From..To, unbounded unless set | The Box synths' Ramp: see *The Ramp* below |

**Output pin** publishes a source as a float-vector output for ordinary cables.
It keeps updating with the editor closed. A pin with cables cannot be removed
until they are disconnected. Pins are restored before the patch's cables.

**Routing** tab: sources are rows, parameters are columns.

- Drag a cell horizontally for its signed amount; **Shift** for fine steps.
- Double-click a cell to set it to zero.
- Right-click a cell: **Bipolar**, **Invert**, **Clear**.
- Right-click a column header: **Range**, **Voices**, **Clear column**,
  **Remove column**.
- Hover a column header for the parameter's path; a column whose parameter is
  no longer in the patch says so and can be removed.

A column stays in the matrix when all its amounts are zero.

## How a route moves a parameter

```
value = clamp(base + sum(amount x source x range), min, max)
```

- **base** is the parameter's own value: what the user, a cable, a preset,
  MIDI/OSC or the timeline last set.
- **amount** is the cell, -1..1. Negative reverses the direction.
- **range** is the parameter's whole span (max - min), so amount 1 on a 0..1
  control and on a 20..20000 one are proportionate. The column's **Range**
  replaces it: set it for a parameter with no range (amount 1 = that many
  units, no clamping) or to narrow the swing on a very wide one. 0 = automatic.
- **source**, by default (unipolar), adds from 0 up to the full depth above
  the base. A **Bipolar** route swings half the depth either side of it. Ext
  sources are used as they come (-1..1) and Voice always spreads around the
  base.
- The result is clamped to the parameter's range, and rounded for ints.
- **Voices.** The column's **Voices** is how many values that parameter
  receives, so one source can feed eight voices to one parameter and a single
  value to another. 0 (the default) means as many as the widest source routed
  to it. A source with fewer voices than the column repeats across them.
- A scalar parameter takes voice 1. A vector parameter of one value becomes
  one value per voice; a longer vector keeps its size and the voices repeat
  across it.
- Several routes, and several matrices on the same parameter, add up.

## The LFO

The LFO is the Box synths' LFO (`scModulation` and its `ModLfoX` synth) with
the same controls, ranges and maths, computed on the CPU once per frame
(`modulationLfo.h`). Its card shows a bar per voice at its value now, the shape
drawn over the bars, and a dot per voice at its phase offset.

**Timing**

- **Sync**: the rate in **Beats** per cycle (on) or **Rate** in Hz (off).
- **Transport** (with Sync): the phase is computed from the transport's beat
  position, so it is exact under play, pause, seek, loops and frame-stepped
  rendering, and holds while the transport is stopped.
- **Detune**: up to this many Hz added to each voice, a random share per voice.
- **Wander / W.Rate**: each voice's rate drifts by up to Wander Hz along a slow
  random curve of its own. Detune and Wander apply to free-running LFOs only.
- **Phase**: the start phase.
- **Free running / Gate: restart + loop / Gate: one shot + hold**: with a gate
  mode the LFO restarts when its voice's Gate opens, is silent while the Gate is
  closed, and **Restart** restarts it every that many beats while it is open.
- **Pow**: the power of the phase's progression. **Up** / **Down** set a ramp.

**Shape**

- **Round / Skew / Width**, with **Centered**: triangle to cosine to square,
  leaning, and narrowed or held.
- **Noise**: smooth random values in place of the waveform; **Scale** is how
  different the voices' noises are.
- **Rnd**: Stepped (a new value each cycle, **Smooth** glides it), Smooth (a
  curve through the values) or Jumps (both, wrapped). **Same voices** gives
  every voice the same values at its own phase.
- **Gain**, then **S&H** (steps per beat with Sync, per second without) with
  **Glide**, then **Pow**, **BiPow** and **Steps** (levels, both ends included).
- **Seed**: 0 draws a fresh sequence on creation, recall, reset and transport
  restart; any other value repeats. **Repeat loop** replays the same sequence
  on every pass of a transport loop.

**Output**: **Smooth**, a one-pole low-pass of that time.

**Voices** is an Indexer over the LFO's voices, with the Indexer node's own
controls: **NWaves** (how many cycles are spread across the voices: 0 keeps
them in phase, 1 lays one whole cycle from the first to the last), **Invert**,
**Sym**, **Shuf**, **Rand**, **Offset**, **Quant**, **Comb**, **Mod** and
**Normalize**. **Damp** is a fixed gain across the voices, 1 at the first and
falling towards the last, with **Invert** and **Curve**.

## The Ramp

The Ramp is the Box synths' Ramp source (`scRamp` and the `ModRamp` synth) on
the CPU: one trajectory from **From** to **To** over **Time** (beats with
**Beats** on, seconds without), drawn on its card with its value now.

- **Trigger**: **Gate** (the default) starts it when its voice's Gate opens
  and silences it while the Gate is closed; **Free running** runs it from the
  start. **Restart** restarts it every that many beats while the Gate is open.
- **After Time**: **Hold end**, **Loop**, or **Continue end rate** (it carries
  on at the slope it ended with).
- **Integrate rate** reads From and To as rates and integrates them, in spans
  per cycle: acceleration, tape braking, scan ramps.
- **Pow** eases the progression in time. **More** adds **Curve**, **BiPow**,
  **Offset**, the **Output** bounds (Unbounded, Clamp 0..1, Wrap 0..1) and
  **Transport** (with Beats: follow the transport's position).
- **Enabled** off silences it.

A Ramp is not limited to 0..1 unless its Output is bounded, so a route from
it can move a parameter by more than its amount x range.

Envelopes always start from the Gate; **Times in beats** makes their times
follow BPM. A global phase reset restarts every LFO. For reproducible offline
renders use Transport LFOs with a fixed seed.

## In-place display

A parameter that a route is moving right now is shown differently from a
timeline track (coloured badge) or a Custom GUI binding (underline), and all
three can combine:

- Its **name is bold**. A column whose amounts are all zero is not bold.
- Its slider keeps showing and editing the **base** value. Drawn over the
  slider, without taking extra room: a **pale band** for the range the
  modulation can reach and a **bright line** where the value is now (one line
  per voice when a single value becomes several). A parameter with no range
  gets a mark at its right edge instead.
- A vector with several values of its own is drawn as a bar plot. The bars
  stay at the base values; over them, one **pale ribbon** follows each bar's
  lowest to highest reach and a **bright line** traces the modulated values.
- Hovering the name shows the base, the value now, the reach in the
  parameter's own units, and which sources move it.

`ofxOceanodeModulationGui::drawSliderOverlay` (values),
`drawSliderOverlay01` (slider travel, for logarithmic or custom sliders) and
`drawPlotOverlay` / `drawPlotOverlay01` (bar plots) take
plain numbers, so other editors with their own modulation draw the same band
and line. The SuperCollider Boxes do, through `scModulation::drawOverlay`
(sliders) and `drawBarsOverlay` (per-voice bars), for
both their engine targets and their "Modulate with" controls; their modulation
itself is unchanged.

## Saving

- The matrix's sources, columns, amounts and published outputs are saved with
  the node (key `modulation` in its preset file), so presets, copy/paste and
  canvas undo carry them. Columns are stored by parameter path relative to the
  node's canvas and found again after load.
- A modulated parameter is saved as its **base**, never base + modulation:
  presets, node and Macro snapshots, the clipboard and undo all go through
  `ofxOceanodeNode::saveParameterToJson`, which asks
  `ofxOceanodeModulation::serializeBase`.
- Deleting a column, a source or the node returns the parameters to their base.

## Implementation

| File | Role |
| --- | --- |
| `src/ofxOceanodeModulation.h` | The core mechanism: one `ofxOceanodeModulationTarget` per modulated parameter, the registry, and the menu hosts. Header-only, no ImGui or container types. |
| `src/ofxOceanodeModulationGui.h` | The slider overlay and tooltip. |
| `src/Nodes/Default_Nodes/Generators/modulationMatrix.h` | The node: sources, routes, editor, persistence. Header-only. |
| `src/Nodes/Default_Nodes/Generators/modulationLfo.h` | The LFO engine: the Boxes' LFO on the CPU, with an Indexer over its voices. No ImGui. |
| `src/Nodes/ofxOceanodeNodeGui.cpp` | Bold label, base while editing, overlay, the menu entry. |
| `src/Nodes/ofxOceanodeNode.cpp` | Saves the base. |

A target keeps the base and each modulator's contribution (offsets in the
parameter's units, one per voice, plus its reach). It listens to the parameter
ahead of every other listener (`OF_EVENT_ORDER_BEFORE_APP`): a write that is not
its own is the new base, and the listeners that follow receive base +
modulation in its place. So a cable, the timeline or MIDI feeding a modulated
parameter sets its base, and nodes never see the unmodulated value in between.
While a node row is drawn, `EditScope` puts the base in the parameter without
notifying, so widgets read and drag the user's value.

No member was added to `ofxOceanodeAbstractParameter`. Targets live in a
registry keyed by parameter and hold the parameter group's entry weakly to know
when the parameter is gone.

The node computes its sources and applies its routes in `update`. Whether a
modulated node reads this frame's value or the previous one depends on the
order the nodes update in, so there can be one frame of lag.

## Limits of this version

- Sources and amounts are plain editor values, not parameters: they cannot be
  published to the node, put on a timeline or mapped to MIDI, and edits in the
  editor are not canvas-undo steps. Per-cell amount parameters, as the Boxes
  have, are the next step.
- Node Snapshots are off for the node, and a MacroMixer morph between two
  different matrix states replaces the node instead of gliding the amounts.
- Sources update once per frame. LFOs above roughly 20-30 Hz alias.
- Against the Boxes' LFO and Ramp: an LFO cannot be switched into a Ramp or
  back (they are separate sources), a Ramp's voices are not spread by an
  Indexer, there is no "End effect" ending, each control is one value
  for every voice (the Boxes take a value per voice on Rate, Round, Skew and
  others), and the 0..1 result is computed at the frame rate, so S&H, Smooth
  and Glide step with it. The envelope is simpler than the Boxes' (one curve,
  no per-stage curves).
- Only the node GUI shows the base and the overlay. The Inspector and Custom
  GUI widgets show the moving value; editing there still sets the base.
- Connecting a cable to a modulated parameter remembers base + modulation at
  that instant as the value to restore on disconnect.
- When the node itself is destroyed, parameters return to their base without
  notifying their listeners (the graph may be tearing down); they are notified
  again at the next change.
- A copied and pasted matrix keeps its columns: the copy modulates the same
  parameters as the original, so they are moved twice until one is removed.
- A renamed or renumbered node leaves its columns unresolved until they are
  removed and added again.
