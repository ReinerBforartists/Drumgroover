// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Reiner Prokein
// =========================================
// HOW TO — content of the How-To tab's accordion sections (markup: index.html, #howto-*)
// =========================================

function howtoSet(id, html) {
  const el = document.getElementById(id);
  if (el) el.innerHTML = html;
}

howtoSet('howto-overview', `
  DrumGroover is a drum pattern generator and a drum synthesizer in one VST3 instrument. It writes drum patterns for you, plays them with its own built-in drum sounds, and hands the result to your DAW as MIDI.<br>
  <b>Generate.</b> Six instrument groups — Kick, Snare, Hi-Hat, Ride, Toms, Cymbals — plus extra percussion on custom tracks. Every group has a few knobs (how busy, how varied, which grid) and a reroll button; the pattern regenerates as you turn them.<br>
  <b>Arrange.</b> Patterns live in blocks (Verse, Chorus, Bridge, Breaks, Fills). The Song Generator strings blocks together into a song.<br>
  <b>Play.</b> The sound is made inside the plugin. The <b>808</b> and <b>909</b> engines model the circuits of two classic drum machines; the <b>Lo-Fi</b> engine is a simpler alternative. Behind it sits a mixer with effects and sends. The plugin has a stereo output and also plays whatever MIDI notes your DAW or keyboard sends it — every instrument has a fixed MIDI note (Preferences → Show GM Notes shows them).<br>
  <b>Take it with you.</b> Export the song or single blocks as .mid files, or drag them out of the plugin into your DAW. The whole state — patterns, song, sound settings and mixer — is also stored inside your DAW project.<br>
  <b>The tabs:</b> <b>Note Editor</b> (patterns), <b>Song Generator</b> (arrangement), <b>Mixer</b>, <b>Drum Engine</b> (sound), and this <b>How To</b>.
`);

howtoSet('howto-quickstart', `
  <b>1. Set the frame.</b> On the right of the Note Editor, the sidebar holds <b>Genre</b>, <b>Time Signature</b>, <b>Snap</b> and the block's <b>Length</b> and <b>Feel</b>. Genre is only a starting point: it sets a time signature and a baseline Feel and applies matching preset values to Verse, Chorus and Bridge — everything it sets can be changed afterwards. The tempo comes from your DAW.<br>
  <b>2. Shape the groove.</b> The knob clusters above the grid (Kick, Snare, Hi-Hat, Ride, Toms, Cymbals) are the actual instrument. Turn <b>Subdiv</b>, <b>Dens</b> and <b>Var</b> — the pattern of that group regenerates immediately. Details: <i>Note Editor — generating patterns</i>.<br>
  <b>3. Not the right hit?</b> The 🎲 next to a cluster title rerolls that group with a new random seed and the same knob values. The <b>Reroll</b> panel rerolls the whole open block (<b>Block</b>) or all blocks (<b>All</b>).<br>
  <b>4. Use blocks.</b> The row above the grid holds your blocks. Click one to open it, <b>+ Add Block ▾</b> to create more. Each block has its own Feel and its own knob values.<br>
  <b>5. Arrange them.</b> Open the <b>Song Generator</b> tab. <b>Generate Song ▾</b> lays out a complete structure from the blocks you have, or drag blocks onto the timeline yourself.<br>
  <b>6. Listen.</b> Press <b>▶ Play</b> in the plugin, or press play in your DAW — the plugin follows the DAW (see <i>Playing &amp; DAW sync</i>).<br>
  <b>7. Shape the sound.</b> The <b>Mixer</b> tab has faders, pan, effects and sends; the <b>Drum Engine</b> tab changes how each instrument sounds.<br>
  <b>8. Get it out.</b> <b>File ▾ → Export Song</b>, or drag a clip or block out of the plugin into your DAW (see <i>Export, drag to DAW &amp; projects</i>).
`);

howtoSet('howto-playback', `
  <b>Play button.</b> <b>Play</b> starts playback inside the plugin, a second click stops it. It plays at the tempo of your DAW. In the <b>Note Editor</b> it loops the open block; in the <b>Song Generator</b> the <b>Mixer</b> and the <b>Drum Engine</b> it plays the whole song. Mixer and Drum Engine show the song timeline at the top (click to move the playhead, drag its loop row to loop a part). The How To tab has no playback — switching to it or to a tab of the other playback mode stops it. While playback runs (also the DAW's), turning a knob or dragging a Morph Pad makes no preview sound: you hear the change in the song. The keyboard still sounds when you click it. Edits you make while it plays are picked up live.<br>
  <b>DAW transport.</b> While your DAW plays, the plugin plays the song from the Song Generator at the DAW's position: the DAW's position zero is the start of the song. Jumping around in the DAW is followed. Without a loop range the song plays once and then stays silent; with one, it loops once the DAW position reaches the range.<br>
  <b>Loop range.</b> In the Song Generator drag on the thin loop ruler above the clips to mark a range (at least one bar); right-click the ruler to clear it. The Note Editor has the same kind of ruler for looping part of the open block.<br>
  <b>MIDI notes.</b> MIDI notes sent to the plugin play the matching instrument right away, so you can play the kit from a keyboard or from another MIDI track.<br>
  <b>Mute.</b> The <b>Mute</b> button (top right) silences DrumGroover's output completely, independently of the DAW's own mute.<br>
  <b>Where is the tempo?</b> There is no BPM setting in the plugin: tempo always comes from the DAW. The time signature is set per project in the Note Editor sidebar.
`);

howtoSet('howto-generator', `
  The Note Editor builds patterns from groups. A <b>group</b> is one instrument family with its articulations, e.g. Kick, Snare (center hit, rim shot, side stick, ...), Hi-Hat (closed, tight, open, ...), Ride, Toms, Cymbals. Every group has its own knobs:<br>
  <b>Subdiv</b> — the grid the group's pattern is generated on. Coarser (8th) keeps it simple, finer (up to 64th) allows busier, more detailed patterns. This is independent of the Snap grid, which only affects notes you place by hand.<br>
  <b>Dens</b> (Density) — how many of the grid's steps actually get a hit.<br>
  <b>Edit → Preferences → Pattern Modes</b> lists every card of the open block; pick a card, then its <b>pattern mode</b>. It decides how the group's hits are spread over the grid: <b>C</b> Classic (even spacing, the default), <b>M</b> Metric (strong beats first), <b>S</b> Sine (cross-rhythms), <b>B</b> Bit (driving, self-similar), <b>L</b> Logistic (chaotic but repeatable) and <b>ƒ</b> Formula. The 🎲 gives other variants of the same mode, and the mode is stored per block and group. Break, Intro/Outro and the turnaround Fill (each with its Kick) are listed there too.<br>
  <b>Formula</b> — type your own expression (up to 500 characters) into the field of the panel that <b>Formula...</b> opens (Esc or a click outside closes it), for example <code>sin(i*pi*3/n)+r*0.5</code>, and press Enter. It scores every step and the steps with the highest scores get the hits, so the density stays exact. Pick an <b>Insert preset</b> to start from an example.<br>
  <b>Names:</b> <b>i</b> step, <b>n</b> number of steps, <b>hits</b> hits wanted, <b>s1 s2 s3</b> seed values (0 to 1), <b>r</b> random per step (0 to 1), <b>pi</b>, <b>bar</b> bar within the phrase, <b>bars</b> phrase length. <b>Operators:</b> <code>+ - * / % ^</code> and brackets. <b>Functions:</b> sin, cos, abs, floor, frac, sqrt, min, max, mod, and for fractal and chaotic patterns <b>mandel(x,y)</b> and <b>julia(zx,zy,cx,cy)</b> (escape count of the fractal, up to 32) and <b>logi(r,x,k)</b> (logistic map applied k times). Division by zero gives 0.<br>
  <b>; count</b> — an optional second expression after the formula gives the number of hits for each bar instead of the density. With the group's phrase length set to the block length, <code>0-(i*5)%n ; max(1,hits*(bar+1)/bars)</code> adds one note per bar (preset <b>Klaus Schulze (builds up)</b>); with a phrase length of 1 every bar is the same.<br>
  If a formula has a mistake, the field shows the error underneath and every step scores 0, so the pattern becomes a random one for that seed until you fix it.<br>
  <b>Var</b> (Variation) — the chance of an alternate articulation instead of the plain hit (for example rim shot or edge on the snare, open hi-hat, bell or mute on the ride, other tom voices, other crash voices). It is weighted, not a hard split.<br>
  <b>Ghost</b> (Snare only) — the density of extra quiet notes that fill the gaps between the main hits.<br>
  <b>Phrase length</b> — how many bars are generated independently before the pattern repeats. It is set per instrument: expand a group in the grid (click its header) and use the <b>Phrase Length</b> row at the bottom — drag the handle at the end of the first segment; it snaps to whole bars and regenerates when you let go.<br>
  <b style="display:block;margin-top:12px">Reroll and locking</b>
  The 🎲 next to a group's title keeps the knob values and tries a new random seed. The <b>Reroll</b> panel has two big dice. <b>Block</b> rerolls everything unlocked in the open block (for Breaks, Intros and Outros: their own dials and their Kick). <b>All</b> does that for all regular blocks (Break and Intro/Outro blocks are skipped — reroll those individually). <b>Preferences → Pattern Modes → Reroll</b> picks the method both dice reroll with; the next throw sets that mode on every unlocked group and gives them new seeds. All uses the method chosen in the open block for every block.<br>
  If you edit a note of a group by hand, that whole group is <b>locked</b>: a large 🔒 covers its knobs, and knobs and reroll stop changing it. Click the 🔒 to discard your edits and hand the group back to the knobs, or use <b>Edit ▾ → Discard → All Edits (Block)</b> / <b>(Global)</b>.<br>
  <b>Shift+drag</b> one of the six Density knobs to scale all six proportionally (Energy macro, one undo step).<br>
  <b style="display:block;margin-top:12px">The Main cluster</b>
  The <b>Selected notes</b> block in the sidebar works on the notes you have selected, and does nothing without a selection: <b>Quant</b> pulls their timing toward the Snap grid by the chosen strength (100% = Snap to Grid), <b>Rnd</b> jitters their timing and velocity by the chosen amount, <b>Swing</b> moves the off-beat notes by up to half a step (the Snap step, or the first multiple of it where your selection has off-beat notes, so 8th hi-hats swing on the 8th off-beats even with a 16th Snap): 0 is straight, positive values delay them, negative values push them ahead, +50% is a hard 3:1 swing, and the <b>◀ ▶</b> buttons of <b>Nudge</b> shift them back or forward by an eighth of a Snap step per click — fine timing feel, not quantized. The sliders apply when you let go and always work from the notes as they were when you selected them, so the slider value is the whole effect; <b>Ctrl+click</b> on a slider puts it (and the notes) back to neutral.<br>
  <b style="display:block;margin-top:12px">Custom tracks</b>
  <b>+ Add Track</b> adds an extra percussion instrument (High Conga, Claves, Hand Clap, Maracas, Cowbell, PC-2, Hand Clap 909, Floor Tom 3 909). Pick the instrument and its MIDI note number in the dialog; each instrument can be used once. Its knobs are in the Custom cluster, its sound in the Drum Engine tab (Custom).
`);

howtoSet('howto-ne-edit', `
  <b>Click</b> empty grid space to add a note (snapped to the Snap grid); clicking where a note already sits on that row replaces it.<br>
  <b>Drag</b> from empty grid space to rectangle-select every note the box touches. Hold <b>Shift</b> while dragging to toggle the notes it touches (selected ones are deselected, others added). <b>Delete</b> removes the selection.<br>
  <b>Ctrl+drag</b> along one instrument's row is the pencil: starting on empty grid paints a note at every snap point the drag crosses; starting on an existing note erases every note it crosses.<br>
  <b>Right-drag</b> is a dedicated eraser: it erases every note the pointer sweeps over, in all the rows it crosses. <b>Right-click</b> a note deletes it; right-click empty row space just deselects.<br>
  <b>Drag</b> a note to move it (snaps to the grid); drop it on another row to reassign it to that instrument. A note that is part of a multi-selection moves the whole selection.<br>
  <b>Accent lane</b> (the thin row above the velocity lane): like the accent row of the 808 sequencer it marks positions where <i>every</i> instrument that plays there plays accented. <b>Click</b> toggles a marker at the snapped position, <b>drag</b> paints (or removes, when the drag starts on a marker), <b>right-drag</b> erases. How much an accent differs from a normal hit is set by the <b>percent box</b> at the left of the lane, the same setting as <b>Accent → Amount</b> in the Drum Engine tab; at 0% (the default) accents have no effect.<br>
  <b>Accents in the 909 engine</b> are two separate things that can act together. The lane is the <b>Total Accent</b>: it adds to every drum at that position (hi-hats and cymbals do not respond); its amount is the box at the left of the lane, 0 to 13 like the hardware, and is saved per block. The velocity of a note sets its loudness; MIDI coming from outside plays its velocity directly. The <b>instrument accent</b> belongs to the single note: select notes and press <b>A</b> (or <b>Toggle Accent</b> under <i>Selected notes</i>) to accent them (white centre) or remove the accent. The accent adds to the velocity, which stays as it is. Hi-hat, crash and ride have no accent.<br>
  <b>Velocity lane</b> (under the grid) shows the selected notes, or if nothing is selected the notes of the row you last clicked. With a selection it also offers <b>Vel</b> (shift all selected velocities), <b>Dyn</b> (more or less contrast around their average) and <b>Rnd</b> (random spread). Drag a note's handle to change its velocity (with several notes selected, the whole selection moves together). Drag a rectangle in the lane to select the notes whose velocity head it touches (select by loudness), <b>Shift+drag</b> a rectangle to toggle the notes it catches (selected ones are removed, others added), <b>right-drag</b> a rectangle to deselect, <b>right-click</b> to clear the selection; <b>Ctrl+drag</b> paints velocity freehand across the selected notes the pointer crosses; <b>Alt+drag</b> draws a straight ramp.<br>
  <b>Triplet / Straight zone.</b> Expand a group and drag on its zone row to mark a range with the opposite subdivision: with a straight Snap the group plays triplets inside the range, with a triplet Snap the range stays straight and the rest of the block plays triplets; notes placed by hand snap accordingly; drag the edges of a marked range to resize it, right-click it to remove it.<br>
  <b>Arrow keys</b> nudge the selection (Left/Right in time by one Snap step, Shift = 4×; Up/Down switch each selected note to the previous/next articulation of its group). <b>Ctrl+C / X / V</b> copy, cut and paste at the playhead; <b>Ctrl+A</b> selects all, <b>Ctrl+I</b> inverts the selection.<br>
  <b>Zoom and view.</b> Ctrl+mouse wheel zooms at the cursor, middle-drag pans, <b>F</b> fits the view, <b>Tab</b> hides or shows the sidebar. <b>⛶</b> next to the zoom expands the grid: toolbar and sidebar make room until you click it again.<br>
  <b>Mute / Solo (M / S on a group's header)</b> silence or isolate a whole group while you work: they change the Note Editor's own playback (<b>▶ Play</b> on this tab) and the sounds you trigger by clicking. Solo is exclusive and overrides mute. They do not affect the Song Generator, the Mixer's playback, your DAW or exports — use the Mixer to mute channels there.<br>
  <b>GM notes.</b> <b>Preferences → Show GM Notes</b> adds an editable MIDI note number to every row, to remap an instrument to another note without touching your DAW's mapping.<br>
  <b>Snap to Grid</b> (Edit ▾) moves the selected notes back onto the current grid.
`);

howtoSet('howto-blocks', `
  <b>Blocks</b> are patterns. The row above the grid is the block palette: <b>click</b> a block to open it in the Note Editor, <b>double-click</b> to rename it, <b>right-click</b> to delete it (right-drag deletes several). Regular blocks are Verse, Chorus and Bridge; you can add more.<br>
  <b>+ Add Block ▾</b> (Note Editor) creates an <b>Empty Block</b>, an <b>Intro-style Fill</b> (resolves into what follows), an <b>Outro-style Fill</b> (sits at bar 1 and trails silent), or a <b>Duplicate</b> of the open block. <b>Clear All</b> deletes every block and everything they placed on the timeline.<br>
  Each block has its own <b>Length (Bars)</b>, its own <b>Feel</b> (Straight, Swing or Half-Time — it applies only to this block) and its own copy of all group knobs. <b>Fill Every</b> (the sidebar group is called <b>Turnaround (Fill)</b>) lets a block end with a small fill, a turnaround, every N bars (any whole number, 0 = off); the <b>Fill</b> and <b>Fill Kick</b> dials in the toolbar (Subdiv and Amnt each) shape that fill, the <b>C Crash</b> dial adds a closing crash after it, and <b>Has Hi-Hat</b> decides whether the hi-hat keeps playing through the fill window.<br>
  <b style="display:block;margin-top:12px">Break blocks</b>
  The small <b>+</b> that appears when you hover a regular block adds a <b>Break</b> for that block (it does not place anything on the timeline). A Break has two zones: a <b>copied groove zone</b> — a locked, live mirror of its parent block, shown grayed out — followed by the <b>break-tail</b>, the Break's own generated fill and kick, which you can edit freely. The <b>Break</b> and <b>Break Kick</b> dials in the toolbar (Subdiv and Amnt each) shape them, and <b>Length (Beats)</b> in the Break panel sets how much of the block is break-tail.<br>
  <b>Edit whole block</b> (checkbox in the Break panel) lets you hand-edit the copied groove zone too, which then stops following the parent. Turning it off again discards those edits (and any locked Break/Break Kick edits) and re-syncs the block with its parent.<br>
  Hand-editing a note in the break-tail locks that group (Break or Break Kick): a 🔒 covers that card, and its knobs and reroll stop affecting it until you discard the edit (click the 🔒 or use <b>Edit ▾ → Discard → All Edits (Block)</b>). The 🎲 on <b>Break</b> and <b>Break Kick</b> skips whichever half is locked.<br>
  <b>Intro/Outro-style fills</b> are separate blocks. An Intro block has <b>Intro</b> and <b>Intro Kick</b> dials in the toolbar and an <b>Intro instruments</b> list in the sidebar; an Outro block has the same with <b>Outro</b> in place of Intro.<br>
  Turning group knobs only regenerates parts that are still algorithmically generated; hand-edited groups stay as they are.
`);

howtoSet('howto-song', `
  The Song Generator is the playback order: a timeline in bars with one clip per block.<br>
  <b>Generate Song ▾</b> lays out a complete structure from the blocks you already have — for example 12 Bar Basic, AABA, ABAB, ABCABC, Chorus First, Standard Pop or Extended Pop. Every structure sits between Intro and Outro, and each letter is a section: <b>A</b> = three Verse clips plus the Verse Break, <b>B</b> = the same with Chorus, <b>C</b> = the same with Bridge (hover an entry to see its order). It only arranges existing blocks; it creates no new content, so the patterns are still shaped in the Note Editor. The structures use the standard blocks Intro, Verse, Chorus, Bridge, their Breaks and Outro; missing ones are left out, and blocks you added yourself are placed by hand.<br>
  <b>Drag</b> a block from the palette onto the timeline to insert a copy where you drop it. <b>Drag</b> a clip to move it; hold <b>Shift</b> while dragging to duplicate it. Whatever is in the way is pushed aside just enough to make room — clips never overlap, and a vacated spot stays an empty gap instead of closing up. <b>Consolidate</b> (in the Generate Song menu) closes all gaps while keeping the order.<br>
  <b>Double-click</b> a clip (or its row in the list below) to open its block in the Note Editor. <b>Right-click</b> a clip to delete it (right-drag deletes several); nothing else shifts. <b>Clear All</b> (also in the Generate Song menu) removes every clip but leaves the blocks.<br>
  <b>Selecting.</b> Click selects one clip, Shift+click selects a range, Ctrl/Cmd+click toggles. Drag on empty space to lasso-select (Shift adds, Ctrl/Cmd toggles). <b>Delete</b> removes the selection.<br>
  <b>View.</b> The Zoom slider or Ctrl+mouse wheel zooms, <b>F</b> fits the selected clips (or resets to 100%), and the handle under the timeline changes the clip height (double-click resets).<br>
  <b>Start position and loop.</b> Click or drag on the bar ruler to set where playback starts. Drag on the thin loop ruler above the clips for a loop range of at least one bar; right-click it to clear.<br>
  <b>Drag out.</b> Dragging a clip out of the plugin window onto your DAW inserts the whole song as MIDI (see <i>Export, drag to DAW &amp; projects</i>).
`);

howtoSet('howto-mixer', `
  The Mixer has one strip for every instrument channel — Kick, Snare, Hi-Hat, five toms (Ra Tom 1–3, Fl Tom 1–2), five cymbals, Ride and Custom (all custom tracks) — plus a <b>Kit Gain</b> strip, the <b>Master</b>, and a <b>Reverb</b> and a <b>Delay</b> bus. The mixer settings are saved with the project.<br>
  <b>Signal path.</b> Each instrument's sound goes through Kit Gain, then the channel's effect slots, its fader, pan and mute/solo, and is summed into the Master; the Rev and Del knobs send part of the channel (after the fader) to the Reverb and Delay buses. <b>Solo</b> on the Reverb or Delay strip plays only that effect, without the dry channels.<br>
  <b>On every channel strip:</b> four <b>effect slots</b> (choose None, EQ, Compressor, Saturation, Transient Shaper or Limiter; the gear next to a slot opens that effect's panel), <b>Pan</b>, <b>Rev</b> and <b>Del</b> send knobs, a <b>fader</b> with its dB value (double-click the value to type one), <b>Mute</b> and <b>Solo</b> buttons, an <b>Auto</b> button with a target peak, and a level meter with a peak readout.<br>
  <b>Effect panels</b> float above the UI, can be dragged by their header and several can be open at once. Close them with their X or all at once with <b>Edit ▾ → Close All FX Panels</b>. The EQ panel shows the response curve; the Limiter panel shows the input, the output and the gain reduction.<br>
  <b>Mute and Solo.</b> Solo is exclusive: soloing a channel un-solos all others. Mute and Solo of one channel exclude each other. (Unlike the Note Editor's M/S, these change what you really hear.)<br>
  <b>Reverb and Delay</b> are the two buses fed by the Rev and Del knobs: Reverb has <b>Size</b>, <b>Decay</b> and <b>Damp</b>, Delay has <b>Time</b>, <b>FB</b> (feedback) and <b>Mode</b>. Their faders set how loud the effect returns.<br>
  <b>Kit Gain</b> is one gain on the input of all instrument channels, before their effects and faders (−24 to +24 dB).<br>
  <b>Master.</b> The master strip has its own effect slots and fader and a dB scale. By default the master carries a flat EQ and instrument channels start with empty effect slots. There is no limiter unless you put one into a slot; hits on the same step can then take the sum above 0 dB.<br>
  <b>Auto gain.</b> The <b>Auto</b> button of a strip plays the song and opens a window that measures the loudest peak of that strip. The measurement runs until you apply or cancel. When no higher peak came for 10 seconds the window says so; every higher peak starts the 10 seconds again and lights up the peak value that caused it. While playback is stopped it rests, and <b>Measure more</b> starts playback again, keeping the peak collected so far. <b>Apply</b> (possible at any time once there is a signal) sets the fader so that the peak lands on the strip's target value (the number next to the button). Measuring only covers the part of the song that was played, so for a song with loud parts later on wait until they have been heard. On the Kit Gain strip it sets Kit Gain from the loudest instrument channel. <b>Auto All</b> (Master strip, above its Auto button) measures all instrument channels in one window, and one <b>Apply</b> sets their faders; channels without signal are skipped. The window then asks whether to measure the Master too: <b>Measure Master</b> does that with its own <b>Apply</b> (<b>Skip Master</b> closes and keeps the instruments), <b>Done</b> closes. Kit Gain is not changed; it has its own <b>Auto</b> button. With a limiter at the end of the Master's effects, Auto measures the level going into it and aims no higher than its ceiling, so the Master is set to reach the ceiling without being limited. <b>Esc</b> cancels the open window; <b>Ctrl+Z</b> on the Mixer tab takes the mixer changes back in the order they were made, an Auto run as one step.<br>
  <b>Mixer presets</b> (menu in the top row) load or save the whole mixer: faders, pan, sends, effects and Kit Gain. The <b>Default</b> entry is the mixer that the selected sound engine starts with.<br>
  <b>Song timeline.</b> In the transport row the Mixer shows a read-only overview of the song; click or drag on it to set where playback starts.
`);

howtoSet('howto-engine', `
  The Drum Engine tab is where the sound is shaped. The instrument tabs in the top row (Kick, Snare, Hi-Hat, Tom, Cymbal, Ride, Custom) switch between instrument families. All cards of a family are shown side by side; where they do not fit, scroll with the mouse wheel or the scrollbar (a wheel step over a knob turns the knob, a scroll that is already running goes on). A click on a key of the keyboard scrolls to its card and marks it.<br>
  <b>Cards.</b> Every instrument (every articulation, e.g. Kick High Stack or Snare Rimshot) has a card with its <b>knobs</b> — the controls of the real circuit it models, such as Tone, Decay or Level, plus <b>Pitch</b>, which transposes the sound digitally and is not a circuit control — a <b>Reset</b> button (restores the knobs shown, the knobs of the other engine stay; in Lo-Fi it restores the volume) and a volume. Some instruments also have a <b>Morph Pad</b>: drag it to blend the sound between four corner presets; it retriggers the sound while you hold the mouse button (a hollow dot means a knob was changed by hand since — drag again to resync). <b>Preferences → Retrigger (ms)</b> sets the repeat rate for pads and for the knob preview.<br>
  <b>Accent.</b> <b>Amount</b> sets how hard an accented hit (a marker in the Note Editor's accent lane) drives the drum circuits: 0% = no difference, the sound as before; at 100% the trigger of an accented hit is the full accent of the 808, 14 V instead of the normal 4 V, while normal hits are unchanged. Accented hits get louder and change in tone as in the circuit (from about +4 dB for clap, maracas and PC-2 to about +14 dB for toms, rim shot and cymbal; hi-hats about +10 to +12 dB). It applies to all instruments (PC-2 reaches its maximum at about 25%). Accented hi-hat, cymbal and ride hits are baked into the cache the first time they are played at a new Accent setting; until then they are calculated live. Velocity only sets a note's loudness.<br>
  <b>Accent in the 909 engine.</b> A note's <b>Accent</b> (key <b>A</b>) is its instrument accent, its velocity only sets the loudness, and the <b>Total Accent</b> is added at the positions marked in the accent lane. Its amount is set per block in the Note Editor; <b>Amount</b> here is only for auditioning. The normal level range shrinks by the same amount so that the accent has room below the maximum; at 0% nothing changes. External MIDI notes play by their velocity alone. The switches <b>Accent</b> and <b>Total Accent</b> audition the two, alone or together.<br>
  <b>Polyphony.</b> The row at the top sets how many hits of a group can sound at the same time before the oldest is cut off (Snare, all Toms together, Ride). The Kick and the PC-2 are one circuit each, as in the hardware: a new hit continues the one that is still ringing. So are the open and the closed hi-hat: a new hit takes over from the one still sounding.<br>
  <b>Keyboard.</b> The keys at the bottom play the instruments with their current settings; keys are colored by instrument family. <b>Preferences → Preview on Knob Turn</b> plays the instrument while you turn one of its knobs. The meter on the right shows the peak level of the engine output.<br>
  <b>Engine.</b> The <b>Engine</b> selector (top right) switches the whole kit between <b>808</b>, <b>909</b> and <b>Lo-Fi</b>. In the <b>909</b> engine kick, snare, rim shot, toms, hi-hats, cymbals and ride play the 909 sounds, and their cards show the 909 knobs; the mute hits of cymbal and ride stay 808, and custom tracks keep their own sound. The Lo-Fi engine is simpler: its cards only keep the name, Reset and volume, because it has no adjustable circuit parameters (custom instruments keep their own sound and knobs). Each engine starts with its own default mixer, so switching loads that engine's default mixer settings (unsaved mixer changes are lost; the plugin asks first).<br>
  <b>Custom.</b> The Custom tab holds the extra percussion: High Conga, Claves, Hand Clap, Maracas, Cowbell and PC-2 (808), and Hand Clap 909 and Floor Tom 3 909 (the 909 circuits, in every engine mode; the floor toms are the 909 low tom pitched down). An instrument plays in a pattern once you add it as a track with <b>+ Add Track</b> in the Note Editor; all custom tracks use the Mixer's Custom channel.
`);

howtoSet('howto-cache', `
  Sounds that are expensive to compute are rendered in advance and kept in a cache: hi-hat, cymbal and ride in the <b>808 engine</b>, every instrument except the rim shot in the <b>909 engine</b>. All other instruments are computed live on every hit. Where a sound has several variants, they are played in rotation so that repeated hits do not sound identical. The Lo-Fi engine uses no cache.<br>
  <b>Where.</b> The variants are stored on disk, shared by all projects of the computer (on Windows in %APPDATA%\\DrumGroover\\Cache, on macOS in ~/Library/Application Support/DrumGroover/Cache).<br>
  <b>First start.</b> The first time DrumGroover runs it renders its factory defaults; a dialog <i>Preparing the sound cache</i> shows the progress. On a fast computer this takes a few seconds, on slower ones longer. Later, when you release a knob of a cached instrument, the new setting is baked in the background and a banner <i>Baking new sounds</i> names what is still being baked and shows the progress. You can keep working meanwhile; further changes are queued, the newest first. <b>Cancel</b> in the banner stops the pending bakes (a missing sound is baked again when it is played). When it is done, the status line says <i>New sounds baked</i> for a few seconds.<br>
  <b>Cache menu</b> (Drum Engine tab, 808 and 909 engine):<br>
  <b>Variants per sound</b> — how many variants are baked per setting (1–20). More variants give more variance but need longer baking and more disk space. Type a new count and press <b>Apply</b>; an estimate is shown first, and the new count takes effect when all its samples are baked.<br>
  <b>Cache Size Limit</b> — the maximum disk space (all projects together). When it is exceeded the oldest sets are deleted; the factory defaults are never deleted.<br>
  <b>Rebake at value change</b> — 808 hi-hat, ride and cymbal: bakes a completely new set whenever a knob is released, even if that setting was baked before.<br>
  <b>Clear Cache</b> deletes all variants except the factory defaults; they are baked again as needed. <b>Reset Defaults</b> deletes and rebakes the factory defaults — only needed if you suspect they are damaged.
`);

howtoSet('howto-export', `
  <b>File ▾</b> holds <b>New Project</b> (empty project without custom tracks, with a confirmation if there are unsaved changes), <b>Save Project</b> and <b>Load Project</b> (blocks, song and tracks as a .json file), <b>Export Song</b> (the whole arranged song as one .mid file) and <b>Export All Blocks</b> (one .mid file per block; the name you enter is used as a prefix). Save Project shows an asterisk while there are unsaved changes.<br>
  <b>Drag to your DAW</b> (Windows only). Drag a <b>clip</b> from the Song Generator out of the plugin window onto your DAW's playlist or channel rack (in FL Studio: Playlist or Channel Rack) to insert the <b>whole song</b> as MIDI. To insert a <b>single block</b>, drag its chip from the block palette. Keep the mouse button held while crossing the plugin's border; dropping inside the plugin does nothing.<br>
  Exports contain every instrument and custom track, regardless of Mute/Solo. The 909 instrument accent is written as a higher velocity.<br>
  <b>Project state.</b> Your DAW saves the whole plugin state — patterns, song, sound settings and mixer — inside its own project file automatically. <b>Save Project</b> / <b>Load Project</b> in the File menu are for moving blocks and songs between sessions or sharing them as a separate file; sound settings and the mixer are not in that file.<br>
  <b>Exported MIDI.</b> A multi-track .mid file that uses the plugin's MIDI notes (Preferences → Show GM Notes shows them).
`);

howtoSet('howto-options', `
  <b>Edit → Preferences…</b> opens one window with all settings; it is the same on every tab. Close it with <b>Close</b>, Esc or a click outside.<br>
  <b>General:</b> <b>UI Scale</b> (75%–200%) resizes the plugin window if your DAW allows it. <b>Accessible Zoom</b> enlarges the knob cluster under the cursor on hover (in the Drum Engine the whole card with its pad; Esc closes it) (<b>Zoom Factor</b> sets how much). <b>Show Tooltips</b> turns the hover help on or off. <b>808 Export</b> and <b>909 Export</b> choose per engine whether a song export plays the cache (<i>Cached</i>, default) or computes every hit anew (<i>Live</i>; slow for the 909), <b>Developer Tools</b> enables right-click → Inspect for debugging. All settings except UI Scale are stored for this computer and apply to every project.<br>
  <b>Note Editor:</b> <b>Show GM Notes</b> (a MIDI note field on every row), <b>Show Info String</b> (the small strip above the grid), <b>Show Toolbar</b> (turn it off if you set notes by hand: the group knobs, rerolls and pattern modes, Genre, Feel and the Fill, Break and instrument settings are hidden, while Snap, Time Signature, the block length and the Selected notes tools stay). <b>Pattern Modes</b> lists the method of every group of the open block.<br>
  <b>Mixer &amp; Drum Engine:</b> <b>Peak Hold</b> of the meters, <b>Retrigger</b> (repeat rate of the Morph Pads and the knob preview while held), <b>Preview on Knob Turn</b> (plays the instrument while you turn one of its knobs, not while playback runs).<br>
  <b>Confirm Dialogs:</b> switch each question on or off: unsaved project, unsaved mixer, mixer preset files, cache and baking. Actions that <b>Undo</b> takes back, such as discarding hand edits or clearing blocks, do not ask.<br>
  Tooltips show the name, what the control does and how to use it; hold the pointer still over any control.
`);

// The shortcut lists: one source for the How To tab and for the ? panel next to Mute (dggHotkeysHtml).
const DGG_HOTKEYS = {
  global: `
  <b>Space</b> — play / stop.<br>
  <b>F</b> — fit the view: the current block in the Note Editor, or the whole song (or the selected clips) in the Song Generator.<br>
  <b>Ctrl+Z</b> / <b>Ctrl+Shift+Z</b> (or <b>Ctrl+Y</b>) — undo / redo.<br>
  <b>Ctrl+A</b> / <b>Alt+A</b> — select all eligible notes or clips / clear the selection.<br>
  <b>Ctrl+I</b> — invert the selection (notes in the Note Editor, clips in the Song Generator).<br>
  <b>Del</b> / <b>Backspace</b> — delete the selected notes or clips.<br>
  <b>?</b> or <b>F1</b> — show / hide the shortcut panel next to Mute.<br>`,
  noteEditor: `
  <b>Tab</b> — show / hide the sidebar.<br>
  <b>Arrow Left/Right</b> — nudge the selected notes by one Snap step (<b>Shift</b> = 4×).<br>
  <b>Arrow Up/Down</b> — switch each selected note to the previous / next articulation of its group.<br>
  <b>Ctrl+C</b> / <b>Ctrl+X</b> / <b>Ctrl+V</b> — copy / cut / paste.<br>
  <b>A</b> — 909 engine: accent the selected notes (instrument accent) or remove the accent.<br>
  <b>Ctrl + mouse wheel</b> — zoom at the cursor; <b>middle-drag</b> pans.<br>
  <b>Mouse wheel</b> over a sidebar field — step its value; it applies when the wheel rests.<br>
  <b>Drag</b> — rectangle select.<br>
  <b>Shift+drag</b> — toggle the notes it touches.<br>
  <b>Ctrl+drag</b> — paint / erase notes along a row.<br>
  <b>Right-drag</b> — erase every note it sweeps over, in all rows.<br>
  <b>Click</b> a note — select it; <b>Shift+click</b> toggles it within the selection.<br>
  <b>Right-click</b> a note — delete it.<br>
  <b>Click</b> on the ruler — set the playhead (also while playing).<br>
  <b>Drag</b> on the loop ruler — set the loop range; drag its edges to adjust it; <b>right-click</b> clears it.<br>
  <b>Shift+drag</b> a Density knob — scale all six Density knobs together.<br>`,
  accentLane: `
  <b>Click</b> — toggle an accent marker at that position.<br>
  <b>Drag</b> — paint markers (removes when the drag starts on a marker).<br>
  <b>Right-drag</b> — erase markers.<br>`,
  velocity: `
  <b>Click</b> a bar or head — select that note; <b>Shift+click</b> toggles it within the selection.<br>
  <b>Hold</b> a head, a bar or a velocity slider — the note plays and retriggers while you set its velocity (not while a pattern plays).<br>
  <b>Drag</b> — rectangle select by loudness (only the velocity heads it touches).<br>
  <b>Shift+drag</b> — toggle the notes it touches.<br>
  <b>Right-drag</b> — deselect the notes it touches.<br>
  <b>Right-click</b> — clear the selection.<br>
  <b>Ctrl+drag</b> — paint velocity freehand.<br>
  <b>Alt+drag</b> — straight ramp between two points.<br>
  <b>Drag</b> a velocity head — change its velocity (the whole selection moves together).<br>`,
  timeline: `
  <b>Shift+click</b> a clip — select the range from the anchor clip; <b>Ctrl/Cmd+click</b> toggles it.<br>
  <b>Drag</b> on empty space — lasso-select; <b>Shift+drag</b> adds, <b>Ctrl/Cmd+drag</b> toggles.<br>
  <b>Shift+drag</b> a clip — duplicate instead of move.<br>
  <b>Ctrl + mouse wheel</b> — zoom at the cursor.<br>
  <b>Double-click</b> a clip — open its block in the Note Editor.<br>
  <b>Right-click</b> a clip — delete it; <b>right-drag</b> deletes several.<br>
  <b>Drag</b> on the loop ruler — set the loop range; <b>right-click</b> clears it.<br>`,
  mixer: `
  <b>Ctrl+click</b> a fader or knob — reset it to its default.<br>
  <b>Double-click</b> the dB value under a fader — type an exact value; <b>Enter</b> commits, <b>Escape</b> cancels.<br>`,
  drumEngine: `
  <b>Ctrl+click</b> any slider or knob — reset it to its default.<br>`,
  knobs: `
  <b>Mouse wheel</b> over a knob — step it by one increment.<br>
  <b>Double-click</b> a knob's value — type an exact number; <b>Enter</b> commits, <b>Escape</b> cancels.<br>
  <b>Ctrl+click</b> a knob — reset it to its default.<br>`
};
const DGG_HOTKEY_TITLES = { global: 'Global', noteEditor: 'Note Editor', accentLane: 'Accent lane', velocity: 'Velocity lane', timeline: 'Song Generator', mixer: 'Mixer', drumEngine: 'Drum Engine', knobs: 'Knobs and value fields' };
function dggHotkeySection(key) {
  return `<b class="hk-title" style="display:block;margin-top:12px">${DGG_HOTKEY_TITLES[key]}</b>${DGG_HOTKEYS[key]}`;
}
// The panel next to Mute: global keys, the keys of the tab you are on, and the knob keys. No tab means How To: everything.
function dggHotkeysHtml(tab) {
  const own = tab === 'noteEditor' ? ['noteEditor', 'accentLane', 'velocity'] : (DGG_HOTKEYS[tab] ? [tab] : []);
  return ['global', ...own, 'knobs'].map(dggHotkeySection).join('');
}

howtoSet('howto-hotkeys', `
  Shortcuts work on every tab unless noted, and nothing fires while you are typing in a text field or a dropdown. The <b>?</b> button next to Mute opens the shortcuts of the tab you are on.<br>` + ['global', 'noteEditor', 'accentLane', 'velocity', 'timeline', 'mixer', 'drumEngine', 'knobs'].map(k => dggHotkeySection(k) + (k === 'noteEditor' ? '  Mouse gestures are described in <i>Note Editor — editing by hand</i>.<br>' : '')).join(''));

howtoSet('howto-troubleshooting', `
  <b>No sound.</b> (1) Is the <b>Mute</b> button (top right) lit? (2) In the Mixer, check the channel's fader, Mute/Solo buttons and Kit Gain, and the effects on the master. (3) In your DAW the plugin must be loaded as an instrument with its output routed to a mixer track. (4) Press the plugin's own <b>▶ Play</b>, or start the DAW transport and check that the Song Generator contains clips. (5) On the very first start wait until the <i>Preparing the sound cache</i> dialog is gone.<br>
  <b>Blank window.</b> The interface needs the Microsoft Edge WebView2 Runtime. It comes with current Windows 11; older systems may need to install it.<br>
  <b>Turning a knob changes nothing.</b> The group is probably locked by a hand edit — look for the 🔒 on its card and click it, or use Edit ▾ → Discard.<br>
  <b>Muting a group in the Note Editor does not silence the song.</b> Its M/S buttons only affect the Note Editor's own playback and the sounds you click. Mute channels in the Mixer for the Song Generator and your DAW.<br>
  <b>A hi-hat, ride or cymbal sounds different for a moment after changing a knob.</b> The new setting is being baked into the sound cache; the <i>Baking new sounds</i> banner shows the progress.<br>
  <b>Where is the tempo / BPM?</b> It comes from the DAW; the plugin has no tempo control.<br>
  <b>Shortcuts do nothing.</b> They are disabled while a text field or dropdown has the focus — click on an empty area first.
`);

// =========================================
// Export: the whole How-To as one standalone HTML file with every section open
// =========================================

async function howtoBuildHtml() {
  let logo = '';
  try {
    const blob = await (await fetch('drumgrooverlogo.png')).blob();
    const base64 = await new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(String(reader.result).split(',')[1]);
      reader.onerror = reject;
      reader.readAsDataURL(blob);
    });
    logo = `<img class="logo" alt="DrumGroover" src="data:image/png;base64,${base64}">`;
  } catch (e) { /* the page works without the logo */ }

  const credits = [...document.querySelectorAll('#howtoCredits > div')]
    .map(d => `<div${d.className ? ' class="' + d.className + '"' : ''}>${d.innerHTML}</div>`)
    .join('\n');

  const sections = [...document.querySelectorAll('.howto-section')]
    .map(d => `<h2>${d.querySelector('summary').innerHTML}</h2>\n<div class="body">${d.querySelector('.howto-body').innerHTML}</div>`)
    .join('\n');

  return `<!doctype html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>DrumGroover — How To</title>
<style>
  body { background:#1B1B1F; color:#E6E6E6; font:14px/1.6 Inter,'SF Pro Text',-apple-system,system-ui,sans-serif; margin:0; padding:32px 20px; }
  main { max-width:860px; margin:0 auto; }
  img.logo { display:block; height:56px; width:auto; margin:0 auto 28px; }
  .credits { text-align:center; font-size:12px; line-height:1.5; color:#9BA1AB; margin:-14px 0 24px; }
  .credits a { color:#FFD756; }
  .credits .howto-warn { color:#f59e0b; font-weight:600; margin-top:4px; }
  h1 { display:none; font-size:22px; margin:0 0 16px; }
  h2 { font-size:15px; letter-spacing:.06em; text-transform:uppercase; color:#FFD756; border-bottom:1px solid #4A4E56; padding:24px 0 8px; margin:0 0 10px; }
  .body { color:#D0D5DB; }
  .body b { color:#FFFFFF; }
  @media print {
    body { background:#fff; color:#111; padding:0; }
    img.logo { display:none; }
    h1 { display:block; }
    h2 { color:#111; border-color:#999; break-after:avoid; }
    .body { color:#222; }
    .body b { color:#000; }
  }
</style>
</head>
<body>
<main>
${logo}
<div class="credits">
${credits}
</div>
<h1>DrumGroover — How To</h1>
${sections}
</main>
</body>
</html>
`;
}

async function howtoExport() {
  const html = await howtoBuildHtml();
  const filename = 'DrumGroover-HowTo.html';
  if (typeof hostBridge !== 'undefined' && hostBridge.isEmbedded) {
    hostBridge.send('exportHowTo', { html, suggestedFilename: filename });
    return;
  }
  const url = URL.createObjectURL(new Blob([html], { type: 'text/html' }));
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

document.getElementById('howtoExportBtn')?.addEventListener('click', () => { howtoExport().catch(console.error); });
