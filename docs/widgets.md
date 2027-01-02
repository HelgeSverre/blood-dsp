# Widget Library

`blood_dsp_ui.standard_widgets` is a set of ready-made controls and displays with one look. `blood-dsp new` starts a plugin with them. Plugins that draw their own controls do not need this package: the same behaviour without any drawing is in `blood_dsp_ui.canvas_widgets` (see [Your own drawing](#your-own-drawing)).

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/all-dark.png"><img src="widgets/all-light.png" alt="Every widget in one window" width="960"></picture>

`just widget-gallery` opens this window, where every control works. Keys 1 to 4 change the look and key 5 shows the editors that do not fit in the picture.

## Gallery

### Controls

<table>
<tr><td align="center"><a href="#knob"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/knob-dark.png"><img src="widgets/knob-light.png" alt="knob" width="260"></picture><br><code>knob</code></a></td><td align="center"><a href="#slider"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/slider-dark.png"><img src="widgets/slider-light.png" alt="slider" width="260"></picture><br><code>slider</code></a></td><td align="center"><a href="#fader"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/fader-dark.png"><img src="widgets/fader-light.png" alt="fader" width="180"></picture><br><code>fader</code></a></td></tr>
<tr><td align="center"><a href="#number_field"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/number_field-dark.png"><img src="widgets/number_field-light.png" alt="number_field" width="260"></picture><br><code>number_field</code></a></td><td align="center"><a href="#toggle"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/toggle-dark.png"><img src="widgets/toggle-light.png" alt="toggle" width="180"></picture><br><code>toggle</code></a></td><td align="center"><a href="#button"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/button-dark.png"><img src="widgets/button-light.png" alt="button" width="200"></picture><br><code>button</code></a></td></tr>
<tr><td align="center"><a href="#options"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/options-dark.png"><img src="widgets/options-light.png" alt="options" width="260"></picture><br><code>options</code></a></td><td align="center"><a href="#menu-and-menu_list"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/menu-dark.png"><img src="widgets/menu-light.png" alt="menu and menu_list" width="200"></picture><br><code>menu</code>, <code>menu_list</code></a></td><td align="center"><a href="#preset_bar"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/preset_bar-dark.png"><img src="widgets/preset_bar-light.png" alt="preset_bar" width="260"></picture><br><code>preset_bar</code></a></td></tr>
<tr><td align="center"><a href="#text_field"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/text_field-dark.png"><img src="widgets/text_field-light.png" alt="text_field" width="260"></picture><br><code>text_field</code></a></td><td align="center"><a href="#list"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/list-dark.png"><img src="widgets/list-light.png" alt="list" width="200"></picture><br><code>list</code></a></td></tr>
</table>

### Editors

<table>
<tr><td align="center"><a href="#xy_pad"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/xy_pad-dark.png"><img src="widgets/xy_pad-light.png" alt="xy_pad" width="240"></picture><br><code>xy_pad</code></a></td><td align="center"><a href="#envelope"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/envelope-dark.png"><img src="widgets/envelope-light.png" alt="envelope" width="260"></picture><br><code>envelope</code></a></td><td align="center"><a href="#steps"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/steps-dark.png"><img src="widgets/steps-light.png" alt="steps" width="260"></picture><br><code>steps</code></a></td></tr>
<tr><td align="center"><a href="#keyboard"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/keyboard-dark.png"><img src="widgets/keyboard-light.png" alt="keyboard" width="260"></picture><br><code>keyboard</code></a></td><td align="center"><a href="#waveform"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/waveform-dark.png"><img src="widgets/waveform-light.png" alt="waveform" width="260"></picture><br><code>waveform</code></a></td></tr>
<tr><td align="center"><a href="#envelope_ahdsr"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/envelope_ahdsr-dark.png"><img src="widgets/envelope_ahdsr-light.png" alt="envelope_ahdsr" width="260"></picture><br><code>envelope_ahdsr</code></a></td><td align="center"><a href="#breakpoints"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/breakpoints-dark.png"><img src="widgets/breakpoints-light.png" alt="breakpoints" width="260"></picture><br><code>breakpoints</code></a></td><td align="center"><a href="#xy_pad_with_trail"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/xy_trail-dark.png"><img src="widgets/xy_trail-light.png" alt="xy_trail" width="200"></picture><br><code>xy_pad_with_trail</code></a></td></tr>
</table>

### Displays

<table>
<tr><td align="center"><a href="#spectrum"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/spectrum-dark.png"><img src="widgets/spectrum-light.png" alt="spectrum" width="260"></picture><br><code>spectrum</code></a></td><td align="center"><a href="#oscilloscope"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/oscilloscope-dark.png"><img src="widgets/oscilloscope-light.png" alt="oscilloscope" width="260"></picture><br><code>oscilloscope</code></a></td><td align="center"><a href="#level_meter"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/level_meter-dark.png"><img src="widgets/level_meter-light.png" alt="level_meter" width="260"></picture><br><code>level_meter</code></a></td></tr>
<tr><td align="center"><a href="#gain_reduction_meter"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/gain_reduction_meter-dark.png"><img src="widgets/gain_reduction_meter-light.png" alt="gain_reduction_meter" width="260"></picture><br><code>gain_reduction_meter</code></a></td><td align="center"><a href="#loudness_meter"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/loudness_meter-dark.png"><img src="widgets/loudness_meter-light.png" alt="loudness_meter" width="260"></picture><br><code>loudness_meter</code></a></td><td align="center"><a href="#correlation_meter"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/correlation_meter-dark.png"><img src="widgets/correlation_meter-light.png" alt="correlation_meter" width="260"></picture><br><code>correlation_meter</code></a></td></tr>
</table>

### Layout and status

<table>
<tr><td align="center"><a href="#panel"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/panel-dark.png"><img src="widgets/panel-light.png" alt="panel" width="260"></picture><br><code>panel</code></a></td><td align="center"><a href="#heading"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/heading-dark.png"><img src="widgets/heading-light.png" alt="heading" width="260"></picture><br><code>heading</code></a></td><td align="center"><a href="#lamp"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/lamp-dark.png"><img src="widgets/lamp-light.png" alt="lamp" width="260"></picture><br><code>lamp</code></a></td></tr>
<tr><td align="center"><a href="#tooltip"><picture><source media="(prefers-color-scheme: dark)" srcset="widgets/tooltip-dark.png"><img src="widgets/tooltip-light.png" alt="tooltip" width="220"></picture><br><code>tooltip</code></a></td></tr>
</table>

## Set up

1. Put the font in the plugin and list it in `plugin.json`. `blood-dsp new` does this. The files are in `assets/fonts/`; ship `InstrumentSans-OFL.txt` with them.

   ```json
   "assets": ["fonts/instrument-sans-regular.ttf", "fonts/instrument-sans-semibold.ttf"]
   ```

2. Keep a `Canvas2D` and a `WidgetContext` in the UI state.
3. In each frame: clear, load the fonts, fill the ground, draw the widgets, then open lists and the tooltip last.

   ```blood
   let look = blood_dsp_ui.standard_widgets.Look.graphite()
   u.canvas.clear(520u32, 280u32)
   u.ctx.begin_frame()
   blood_dsp_ui.standard_widgets.register_fonts(mut u.canvas, "fonts/instrument-sans-regular.ttf", "fonts/instrument-sans-semibold.ttf", look)
   u.canvas.fill_rrect(blood_dsp_ui.layout.rect(0.0f32, 0.0f32, 520.0f32, 280.0f32), look.ground, 0.0f32)
   blood_dsp_ui.standard_widgets.toggle(mut u.canvas, mut u.ctx, store, 0u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 140.0f32, 28.0f32), "Sync", "", look)
   blood_dsp_ui.standard_widgets.tooltip(mut u.canvas, u.ctx, look)
   ```

4. Pass pointer and key events to `WidgetContext`. Parameters are written for you; the returned `UiAction` reports the rest.

   ```blood
   let act = u.ctx.handle_pointer(store, kind, x, y, delta, modifiers)
   if act.dirty { u.dirty = true }
   ```

   `WidgetContext.handle_key` returns the same actions for the keyboard, so put what follows in one function and call it after both. The examples below say "in the action code" for that place.

To use one of the fonts built into the framework instead, skip step 1 and `register_fonts` and take `look.with_fonts(blood_dsp_ui.canvas.FONT_REGULAR, blood_dsp_ui.canvas.FONT_BOLD)`.

### Parameters that every widget shares

| Parameter | Type | Meaning |
|---|---|---|
| `c` | `mut Canvas2D` | Where to draw |
| `ctx` | `mut WidgetContext` | Pointer, focus and open menu. Displays that take no input leave it out |
| `store` | `Shared<ParamStore>` | The plugin's parameters. Only for widgets that change them |
| `tooltip` | `str` | Shown by `tooltip` when the pointer rests on the control; `""` for none |
| `look` | `Look` | Colours, fonts and whether the control can be used |

The tables below list what each widget adds to these, in the order of the call.

### Gestures

| Input | Effect |
|---|---|
| Drag | Changes the value; knobs and numbers go up and down |
| Shift + drag | Ten times finer |
| Double-click | Back to the default, set with `WidgetContext.set_param_default` |
| Wheel | One small step on knobs, sliders and faders |
| Tab, Shift + Tab | Next and previous control. A list, a row of steps and the points of `breakpoints` are one stop each. Piano keys, spectrum points and waveform markers need the pointer |
| Arrow keys | One step of a value, with Shift a fifth of it; the next row of a list or an open menu |
| Home, End | Lowest and highest value; first and last row |
| Enter, Space | Presses a button, switches a toggle, opens a menu or chooses its row, starts a text field |
| Escape | Closes an open menu, then clears the focus |
| Steps | Left and Right choose a step, Up and Down set its level, Enter turns it off or on, Delete turns it off |
| Breakpoints | Left and Right choose a point, Up and Down set its level, Shift + Left and Right move it, Enter adds a point after it, Delete removes it |

## Looks

<img src="widgets/looks.png" alt="The same panel in Graphite, Paper, Dark Studio and Light Lab" width="960">

`Look.graphite()` and `Look.paper()` are neutral; `Look.dark_studio()` and `Look.light_lab()` have a red of their own. Most plugins take one of them and set their own colour:

```blood
let look = blood_dsp_ui.standard_widgets.Look.graphite().with_mark(blood_dsp_ui.layout.hex(0x52D6C8u32))
```

| Field | Use |
|---|---|
| `ground`, `surface`, `raised` | Window, control, control under the pointer |
| `line` | Empty track, borders and grid |
| `text`, `quiet` | Values and names; labels and scales |
| `mark` | The value line and the fill of what is chosen |
| `modulation` | Modulators, playheads and targets |
| `warn`, `hot` | Level above −6 dB and above 0 dB |
| `font`, `font_strong` | Canvas font slots, `FONT_USER_0` and `FONT_USER_1` at first |

- Text on a filled control turns black or white by itself (`look.on_mark()`).
- Keep `contrast(look.mark, look.surface)` at 3 or more. The four looks meet this, and 4.5 for all text; a test checks it.

### States

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/states-dark.png"><img src="widgets/states-light.png" alt="A knob in its normal state, under the pointer, with keyboard focus and disabled" width="560"></picture>

`look.disabled()` draws a control faint and stops its input:

```blood
let filter_look = if filter_on { look } else { look.disabled() }
```

## Controls

### knob

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/knob-dark.png"><img src="widgets/knob-light.png" alt="knob" width="640"></picture>

Rotary control for one parameter. The line starts at the bottom left, or at the top for a two-way value, and turns inward at the value to become the pointer. The dial fills the height that the texts leave: 84 px gives a 44 px dial (`KNOB_MEDIUM`), 112 px a 72 px dial (`KNOB_LARGE`) and 68 px a 28 px dial (`KNOB_SMALL`).

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | Label, dial and value together |
| `label` | `str` | Name above the dial; `""` leaves it out |
| `value` | `str` | Formatted value below the dial; `""` leaves it out |
| `style` | `KnobStyle` | `plain()`, `two_way()` or `stepped(n)` for n + 1 positions. `.with_modulation(amount)` adds an outer line that shows how far a modulator moves the value now, −1 to 1 of the range |

```blood
let value = blood_dsp_params.format.format_plain_str(spec, plain)
let style = blood_dsp_ui.standard_widgets.KnobStyle.plain().with_modulation(lfo_now)
blood_dsp_ui.standard_widgets.knob(mut c, mut ctx, store, 0u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 84.0f32, 84.0f32), "Cutoff", value, style, "", look)
```

### slider

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/slider-dark.png"><img src="widgets/slider-light.png" alt="slider" width="260"></picture>

Horizontal slider with its name and value on the line above. A press on the track jumps there. 42 px high, or 20 px without texts.

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | Texts and track |
| `label` | `str` | Name, at the left |
| `value` | `str` | Formatted value, at the right |
| `bipolar` | `bool` | The line starts at the centre |

```blood
blood_dsp_ui.standard_widgets.slider(mut c, mut ctx, store, 1u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 220.0f32, 42.0f32), "Mix", "38 %", false, "", look)
```

### fader

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/fader-dark.png"><img src="widgets/fader-light.png" alt="fader" width="180"></picture>

Vertical fader with a scale of eleven marks: value above, name below. At least 48 px wide and 120 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | Texts and track |
| `label` | `str` | Name below |
| `value` | `str` | Formatted value above |
| `bipolar` | `bool` | The line starts at the centre |

```blood
blood_dsp_ui.standard_widgets.fader(mut c, mut ctx, store, 2u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 60.0f32, 192.0f32), "Volume", "-4.8", false, "Output level", look)
```

### number_field

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/number_field-dark.png"><img src="widgets/number_field-light.png" alt="number_field" width="300"></picture>

A number that is dragged up and down like a knob. The thin line along the lower edge shows where the value is in its range. Good for tempo, tuning and other values that people read as numbers. 44 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | Label and field |
| `label` | `str` | Name above; `""` leaves it out |
| `value` | `str` | Formatted value |
| `bipolar` | `bool` | The line starts at the centre |

```blood
blood_dsp_ui.standard_widgets.number_field(mut c, mut ctx, store, 3u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 120.0f32, 44.0f32), "Tempo", "124.0", false, "", look)
```

### toggle

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/toggle-dark.png"><img src="widgets/toggle-light.png" alt="toggle" width="180"></picture>

On/off switch with its label. On when the normalized value is 0.5 or more. The whole rect can be clicked. 28 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | Switch and label |
| `label` | `str` | Name, to the right of the switch |

```blood
blood_dsp_ui.standard_widgets.toggle(mut c, mut ctx, store, 4u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 140.0f32, 28.0f32), "Sync", "", look)
```

### button

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/button-dark.png"><img src="widgets/button-light.png" alt="button" width="200"></picture>

Push button for something that is not a parameter. `primary` fills it with the plugin's colour; use one at most on a panel. 28 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `action_id` | `i32` | Comes back in `UiAction.id` |
| `r` | `Rect` | The button |
| `label` | `str` | What happens on a click |
| `primary` | `bool` | Filled |

```blood
blood_dsp_ui.standard_widgets.button(mut c, mut ctx, 1i32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 160.0f32, 28.0f32), "Save preset", true, "", look)

// In handle_pointer
if act.kind == blood_dsp_ui.canvas_widgets.HIT_BUTTON && act.id == 1i32 && act.triggered { save() }
```

### options

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/options-dark.png"><img src="widgets/options-light.png" alt="options" width="320"></picture>

A row of two to six choices where one is filled. Stores choice `i` of `n` as `i / (n - 1)`. Use a menu for more. 28 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `param_id` | `u32` | Parameter to read and write |
| `r` | `Rect` | The row, divided evenly |
| `labels` | `[str]` | The choices, in order |

```blood
let filters: [str; 4] = ["Low", "Band", "High", "Notch"]
blood_dsp_ui.standard_widgets.options(mut c, mut ctx, store, 5u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 288.0f32, 28.0f32), filters, "", look)
```

### menu and menu_list

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/menu-dark.png"><img src="widgets/menu-light.png" alt="menu and menu_list" width="200"></picture>

A closed menu that shows the current choice, and its open list. They are two calls because the list must be drawn after everything else. The list opens below the menu, or above it when there is no room. Escape or a click beside it closes it.

| Parameter | Type | Meaning |
|---|---|---|
| `menu_id` | `i32` | The same number in both calls, unique in the plugin |
| `r` | `Rect` | The closed menu (`menu` only) |
| `current` | `str` | Text of the current choice (`menu` only) |
| `items` | `[str]` | All choices (`menu_list` only) |
| `selected` | `i32` | Row with the dot (`menu_list` only) |

```blood
let waves: [str; 3] = ["Sine", "Triangle", "Saw"]
blood_dsp_ui.standard_widgets.menu(mut c, mut ctx, 1i32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 168.0f32, 28.0f32), waves[u.wave.to_u64()], "", look)
// ... all other widgets ...
blood_dsp_ui.standard_widgets.menu_list(mut c, mut ctx, 1i32, waves, u.wave, look)

// In the action code
if act.kind == blood_dsp_ui.canvas_widgets.HIT_DROPDOWN_ITEM && act.id == 1i32 && act.triggered { u.wave = act.opt }
```

### preset_bar

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/preset_bar-dark.png"><img src="widgets/preset_bar-light.png" alt="preset_bar" width="440"></picture>

Previous, next, name, A/B comparison and copy. The dot after the name says that the preset was changed. At least 220 px wide, 28 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The whole bar |
| `state` | `PresetBarState` | Keep one in the UI state: number of presets, current one, `edited`, `ab_is_b` |
| `name` | `str` | Name of the current preset |

```blood
blood_dsp_ui.standard_widgets.preset_bar(mut c, mut ctx, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 400.0f32, 28.0f32), u.presets, names[u.presets.cur_preset.to_u64()], look)

// In handle_pointer
if act.triggered {
    if act.kind == blood_dsp_ui.canvas_widgets.HIT_PRESET_PREV { load(u.presets.step_prev()) }
    if act.kind == blood_dsp_ui.canvas_widgets.HIT_PRESET_NEXT { load(u.presets.step_next()) }
    if act.kind == blood_dsp_ui.canvas_widgets.HIT_PRESET_MENU { u.ctx.open_menu(2i32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 280.0f32, 28.0f32)) }
}
```

`HIT_AB_TOGGLE` and `HIT_AB_COPY` report the other two parts. `blood_dsp_ui.canvas_widgets.ABBank` stores the two sides. `menu_list` with the id given to `open_menu` draws the list of presets.

### text_field

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/text_field-dark.png"><img src="widgets/text_field-light.png" alt="text_field" width="340"></picture>

One line of editable text with a caret and a selection. 28 px high. It needs a `gui_key` function on the plugin's Shared struct, which `blood-dsp new` makes.

| Parameter | Type | Meaning |
|---|---|---|
| `id` | `i32` | Comes back in `UiAction.id` |
| `r` | `Rect` | The field |
| `state` | `TextFieldState` | Keep one in the UI state; `TextFieldState.new(text, max_len)` |
| `placeholder` | `str` | Shown while the field is empty |

```blood
blood_dsp_ui.standard_widgets.text_field(mut c, mut ctx, 10i32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 142.0f32, 28.0f32), u.name, "Preset name", look)

// In handle_pointer
if kind == blood_dsp_ui.canvas.PTR_DOWN { u.name.blur() }
// In the action code
if act.kind == blood_dsp_ui.canvas_widgets.HIT_CUSTOM && act.id == 10i32 && act.triggered { u.name.focus(false) }
// In handle_key, before WidgetContext.handle_key
if key == blood_dsp_ui.canvas.KEY_TAB { u.name.blur() }
if u.name.focused { let _ = u.name.handle_key(key, codepoint, modifiers) }
```

### list

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/list-dark.png"><img src="widgets/list-light.png" alt="list" width="200"></picture>

Scrolling list with one chosen row. Rows are 26 px high (`LIST_ROW_H`). Only the visible rows are drawn.

| Parameter | Type | Meaning |
|---|---|---|
| `id` | `i32` | Comes back in `UiAction.id`; `UiAction.opt` is the row. Shares its numbers with `text_field` |
| `r` | `Rect` | The list |
| `items` | `[str]` | All rows |
| `selected` | `i32` | Filled row, −1 for none |
| `scroll` | `ScrollState` | Keep one in the UI state |

```blood
let r = blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 168.0f32, 188.0f32)
u.scroll.set_extents(names.len().to_f32() * blood_dsp_ui.standard_widgets.LIST_ROW_H, r.h - 4.0f32)
blood_dsp_ui.standard_widgets.list(mut c, mut ctx, 12i32, r, names, u.sample, u.scroll, look)

// In handle_pointer, first
if blood_dsp_ui.standard_widgets.list_scroll(mut u.scroll, r, kind, x, y, delta) { u.dirty = true; return }
// In the action code; list_show scrolls to a row that the keyboard reached
if act.kind == blood_dsp_ui.canvas_widgets.HIT_CUSTOM && act.id == 12i32 && act.triggered {
    u.sample = act.opt
    blood_dsp_ui.standard_widgets.list_show(mut u.scroll, act.opt)
}
```

## Editors

### xy_pad

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/xy_pad-dark.png"><img src="widgets/xy_pad-light.png" alt="xy_pad" width="240"></picture>

Two parameters on one surface. A press jumps to the pointer, Shift drags ten times finer and a double-click resets both. Tab reaches the two parameters one after the other.

| Parameter | Type | Meaning |
|---|---|---|
| `param_x` | `u32` | Left to right |
| `param_y` | `u32` | Bottom to top |
| `r` | `Rect` | The surface |
| `label_x` | `str` | Name at the lower right |
| `label_y` | `str` | Name at the upper left |

```blood
blood_dsp_ui.standard_widgets.xy_pad(mut c, mut ctx, store, 0u32, 1u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 200.0f32, 180.0f32), "Cutoff", "Resonance", "", look)
```

### xy_pad_with_trail

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/xy_trail-dark.png"><img src="widgets/xy_trail-light.png" alt="xy_trail" width="240"></picture>

`xy_pad` that shows where the handle came from, whether a hand, automation or a modulator moved it. The trail runs out within 40 frames after the last move.

| Parameter | Type | Meaning |
|---|---|---|
| `param_x` to `label_y` | | As for `xy_pad` |
| `trail` | `XyTrail` | Keep one in the UI state and call `follow` once per frame with the two values, 0 to 1. It returns true while the window must be drawn again |

```blood
if u.trail.follow(cutoff, resonance) { u.dirty = true }
blood_dsp_ui.standard_widgets.xy_pad_with_trail(mut c, mut ctx, store, 0u32, 1u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 200.0f32, 180.0f32), "Cutoff", "Resonance", u.trail, "", look)
```

### envelope

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/envelope-dark.png"><img src="widgets/envelope-light.png" alt="envelope" width="460"></picture>

Attack, decay, sustain and release. Three handles: attack moves sideways, decay and sustain share the middle one, release moves sideways. Below 360 px of width the names shrink to A, D, S and R. At least 220 × 100 px.

| Parameter | Type | Meaning |
|---|---|---|
| `p` | `EnvelopeParams` | The four parameter numbers |
| `r` | `Rect` | Graph and texts |
| `values` | `[str]` | Four formatted values, in the order A, D, S, R |
| `playhead` | `f32` | 0 to 4, one unit per stage; below 0 it is hidden |

```blood
let p = blood_dsp_ui.standard_widgets.EnvelopeParams { attack: 0u32, decay: 1u32, sustain: 2u32, release: 3u32 }
let values: [str; 4] = ["12 ms", "42 ms", "60 %", "63 ms"]
blood_dsp_ui.standard_widgets.envelope(mut c, mut ctx, store, p, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 420.0f32, 180.0f32), values, -1.0f32, look)
```

### envelope_ahdsr

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/envelope_ahdsr-dark.png"><img src="widgets/envelope_ahdsr-light.png" alt="envelope_ahdsr" width="520"></picture>

`envelope` with a delay before the attack and a hold after it, each with a handle of its own. With all six stages the names shrink to letters below 528 px of width. At least 300 × 100 px. `blood_dsp_core.envelopes.AhdsrEnv` plays it.

| Parameter | Type | Meaning |
|---|---|---|
| `p` | `AhdsrParams` | The parameter numbers. `delay` and `hold` may be −1 to leave that stage out |
| `r` | `Rect` | Graph and texts |
| `values` | `[str]` | One formatted value for each stage that is shown, in the order D, A, H, D, S, R |
| `playhead` | `f32` | 0 to 6, one unit per stage; below 0 it is hidden |

```blood
let p = blood_dsp_ui.standard_widgets.AhdsrParams { delay: -1i32, attack: 0u32, hold: 1i32, decay: 2u32, sustain: 3u32, release: 4u32 }
let values: [str; 5] = ["12 ms", "18 ms", "42 ms", "60 %", "63 ms"]
blood_dsp_ui.standard_widgets.envelope_ahdsr(mut c, mut ctx, store, p, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 520.0f32, 220.0f32), values, -1.0f32, look)
```

### breakpoints

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/breakpoints-dark.png"><img src="widgets/breakpoints-light.png" alt="breakpoints" width="640"></picture>

Envelope with 2 to 16 points, for `blood_dsp_core.envelopes.MultiStageEnv`. Drag a point to move it between its neighbours, or the small handle between two points to bend the line. A double-click on the background adds a point, on a point removes it, and on a small handle makes the line straight. The tinted area is the loop and the upright line the sustain point.

| Parameter | Type | Meaning |
|---|---|---|
| `id` | `i32` | Comes back in `UiAction.id`. Shares its numbers with `steps` |
| `r` | `Rect` | The editor |
| `b` | `Breakpoints` | Keep one in the UI state. `nodes` are the points, `sustain` is −1 for none, `loop_mode`, `loop_from` and `loop_to` set the loop |
| `span_ms` | `f32` | Time from the left to the right edge |
| `playhead_ms` | `f32` | Time since the start; below 0 it is hidden |

The points are not parameters: save them with the plugin's state, and send them to the audio side when `edit` returns true.

```blood
blood_dsp_ui.standard_widgets.breakpoints(mut c, mut ctx, 14i32, r, u.points, 2000.0f32, -1.0f32, look)

// In the action code; `kind` is the pointer event, or 0 for a key
if u.points.edit(act, u.ctx, kind, 14i32, r, 2000.0f32) { u.dirty = true; u.points_changed = true }
// Where the envelope is set up
u.points.apply_to(mut env)
```

### steps

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/steps-dark.png"><img src="widgets/steps-light.png" alt="steps" width="420"></picture>

Sequencer row. The height of a step is its level and the line below marks the step that plays. A click turns a step off or on, and a drag of more than 4 px sets its level. 90 px high in the picture.

| Parameter | Type | Meaning |
|---|---|---|
| `id` | `i32` | Comes back in `UiAction.id`; `UiAction.opt` is the step |
| `r` | `Rect` | Steps and numbers |
| `levels` | `[f32]` | 0 (off) to 1, one for each step |
| `playing` | `i32` | Current step, −1 for none |

```blood
blood_dsp_ui.standard_widgets.steps(mut c, mut ctx, 13i32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 388.0f32, 90.0f32), u.levels.view_of(), 6i32, look)

// In the action code
if act.kind == blood_dsp_ui.canvas_widgets.HIT_CUSTOM_DRAG && act.id == 13i32 {
    let i = act.opt.to_u64()
    u.levels[i] = blood_dsp_ui.standard_widgets.step_level(act, u.ctx, u.levels[i])
}
```

### keyboard

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/keyboard-dark.png"><img src="widgets/keyboard-light.png" alt="keyboard" width="500"></picture>

Playable keyboard of one to six octaves. Every press has velocity 100, and a drag slides from key to key. Lit keys use the plugin's colour, or `modulation` when that colour is black or white.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | All keys |
| `state` | `PianoKeybedState` | Keep one in the UI state: `new(lowest_note, octaves)`. `set_note_active` lights a key for incoming MIDI |

```blood
blood_dsp_ui.standard_widgets.keyboard(mut c, mut ctx, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 468.0f32, 98.0f32), u.keys, look)

// In handle_pointer
u.keys.apply_action(act)
```

`WidgetContext.pop_midi` hands over the note messages, one at a time.

### waveform

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/waveform-dark.png"><img src="widgets/waveform-light.png" alt="waveform" width="440"></picture>

Recorded sound with a loop. The two loop edges are parameters with a handle each. What is outside the loop is faint.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The display |
| `lows` | `[f32]` | Lowest sample of each column, −1 to 1 |
| `highs` | `[f32]` | Highest sample of each column, −1 to 1 |
| `loop_start` | `i32` | Parameter, −1 for no loop |
| `loop_end` | `i32` | Parameter, −1 for no loop |
| `playhead` | `f32` | 0 to 1; below 0 it is hidden |

```blood
blood_dsp_ui.standard_widgets.waveform(mut c, mut ctx, store, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 408.0f32, 148.0f32), lows, highs, 0i32, 1i32, 0.4f32, look)
```

Calculate `lows` and `highs` once when the sound is loaded, not in every frame.

## Displays

### spectrum

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/spectrum-dark.png"><img src="widgets/spectrum-light.png" alt="spectrum" width="720"></picture>

A frequency display in layers, so a plugin draws the ones it has. `spectrum` draws the background and the scales, `spectrum_line` one line and `curve_point` a handle. `spectrum_points` turns FFT bins into points on the logarithmic axis and keeps the loudest bin of each.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The same rect in every call |
| `range` | `SpectrumRange` | Frequencies and levels shown; `SpectrumRange.full()` is 20 Hz to 20 kHz, +18 to −48 dB |
| `db` | `[f32]` | Levels at even steps along the axis (`spectrum_line`) |
| `trace` | `u32` | `TRACE_INPUT`, `TRACE_OUTPUT`, `TRACE_PEAK` or `TRACE_CURVE` (`spectrum_line`) |
| `param_x`, `param_y` | `i32` | Parameters of the handle, −1 for none (`curve_point`) |
| `x`, `y` | `f32` | Centre of the handle (`curve_point`) |
| `span_w`, `span_h` | `f32` | Pixels of travel for the full range of each parameter (`curve_point`) |

```blood
let range = blood_dsp_ui.standard_widgets.SpectrumRange.full()
let r = blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 688.0f32, 208.0f32)
blood_dsp_ui.standard_widgets.spectrum_points(bins_db, 48000.0f32, 2048u32, range, mut u.points)
blood_dsp_ui.standard_widgets.spectrum(mut c, r, range, look)
blood_dsp_ui.standard_widgets.spectrum_line(mut c, r, range, u.points.view_of(), blood_dsp_ui.standard_widgets.TRACE_OUTPUT, look)

let plot = blood_dsp_ui.standard_widgets.spectrum_plot(r)
let x = plot.x + plot.w * range.freq_to_norm(730.0f32)
let y = plot.bottom() - plot.h * range.db_to_norm(7.0f32)
blood_dsp_ui.standard_widgets.curve_point(mut c, mut ctx, store, 0i32, 1i32, x, y, plot.w, plot.h * 0.5f32, "", look)
```

`u.points` keeps its length; 240 points are enough for 700 px.

### oscilloscope

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/oscilloscope-dark.png"><img src="widgets/oscilloscope-light.png" alt="oscilloscope" width="340"></picture>

The latest samples as a line.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The display |
| `samples` | `[f32]` | Oldest first, −1 to 1 |
| `triggered` | `bool` | Start at the first upward zero crossing and show half of the samples, so that a steady tone stands still |

```blood
blood_dsp_ui.standard_widgets.oscilloscope(mut c, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 308.0f32, 148.0f32), samples, true, look)
```

### level_meter

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/level_meter-dark.png"><img src="widgets/level_meter-light.png" alt="level_meter" width="360"></picture>

Stereo level from −48 to +6 dBFS with held peaks. It lies flat when the rect is wider than high, and stands otherwise. Neutral below −6 dB, amber up to 0 dB and red above. The plugin decides how fast levels fall. Flat: 48 px high. Standing: 60 px wide.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | Bars and scale |
| `left_db`, `right_db` | `f32` | Level now, dBFS |
| `left_peak_db`, `right_peak_db` | `f32` | Held peak, dBFS |

```blood
blood_dsp_ui.standard_widgets.level_meter(mut c, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 250.0f32, 48.0f32), -9.0f32, -3.5f32, -4.5f32, 1.2f32, look)
```

### gain_reduction_meter

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/gain_reduction_meter-dark.png"><img src="widgets/gain_reduction_meter-light.png" alt="gain_reduction_meter" width="290"></picture>

How far a compressor or limiter turns the signal down, 0 to 20 dB, growing from the right. 42 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | Text, bar and scale |
| `reduction_db` | `f32` | Now, as a positive number |
| `held_db` | `f32` | Largest recent value, 0 for none |

```blood
blood_dsp_ui.standard_widgets.gain_reduction_meter(mut c, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 250.0f32, 42.0f32), 5.2f32, 7.8f32, look)
```

### loudness_meter

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/loudness_meter-dark.png"><img src="widgets/loudness_meter-light.png" alt="loudness_meter" width="340"></picture>

Momentary, short-term and integrated loudness from −36 to 0 LUFS against one target, with the true peak below. The peak turns red above −1 dBTP. 84 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The whole display |
| `v` | `Loudness` | `momentary`, `short_term`, `integrated` and `target` in LUFS, `true_peak` in dBTP |

```blood
let v = blood_dsp_ui.standard_widgets.Loudness { momentary: -11.8f32, short_term: -13.1f32, integrated: -14.6f32, true_peak: -1.4f32, target: -14.0f32 }
blood_dsp_ui.standard_widgets.loudness_meter(mut c, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 300.0f32, 84.0f32), v, look)
```

### correlation_meter

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/correlation_meter-dark.png"><img src="widgets/correlation_meter-light.png" alt="correlation_meter" width="290"></picture>

How alike left and right are: +1 is mono, 0 unrelated and −1 out of phase. Red below 0, because the sound then fades in mono. 42 px high.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | Text, line and scale |
| `correlation` | `f32` | −1 to 1 |

```blood
blood_dsp_ui.standard_widgets.correlation_meter(mut c, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 250.0f32, 42.0f32), 0.62f32, look)
```

## Layout and status

### panel

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/panel-dark.png"><img src="widgets/panel-light.png" alt="panel" width="500"></picture>

A group of controls inside a thin border, named with `heading`.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The group |

```blood
blood_dsp_ui.standard_widgets.panel(mut c, blood_dsp_ui.layout.rect(16.0f32, 16.0f32, 468.0f32, 148.0f32), look)
```

### heading

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/heading-dark.png"><img src="widgets/heading-light.png" alt="heading" width="320"></picture>

The name of a group, 20 px high. Use `heading` inside a `panel`. For a group without a panel, `heading_line` takes the same parameters and adds the line to the right edge in the picture.

| Parameter | Type | Meaning |
|---|---|---|
| `r` | `Rect` | The text, and the line of `heading_line` |
| `title` | `str` | Name of the group |

```blood
blood_dsp_ui.standard_widgets.heading(mut c, blood_dsp_ui.layout.rect(32.0f32, 26.0f32, 436.0f32, 20.0f32), "Filter", look)
blood_dsp_ui.standard_widgets.heading_line(mut c, blood_dsp_ui.layout.rect(20.0f32, 190.0f32, 460.0f32, 20.0f32), "Output", look)
```

### lamp

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/lamp-dark.png"><img src="widgets/lamp-light.png" alt="lamp" width="260"></picture>

Status light with a label: filled when on, an outline when off.

| Parameter | Type | Meaning |
|---|---|---|
| `x`, `y` | `f32` | Left edge and vertical centre |
| `on` | `bool` | Lit |
| `color` | `Color` | Colour when lit: `look.mark`, or `look.hot` for a warning |
| `label` | `str` | What the light says |

```blood
blood_dsp_ui.standard_widgets.lamp(mut c, 20.0f32, 30.0f32, clipped, look.hot, "Clip", look)
```

### tooltip

<picture><source media="(prefers-color-scheme: dark)" srcset="widgets/tooltip-dark.png"><img src="widgets/tooltip-light.png" alt="tooltip" width="220"></picture>

The tooltip of the control under the pointer, in inverted colours. One call, after everything else. The text is the `tooltip` given to each control.

| Parameter | Type | Meaning |
|---|---|---|
| `ctx` | `WidgetContext` | Knows the control under the pointer |

```blood
blood_dsp_ui.standard_widgets.tooltip(mut c, ctx, look)
```

## Your own drawing

Each interactive widget above is a drawing around one call to `WidgetContext`, and the example plugins draw their own controls around the same calls. They register the rect, handle the gestures in the table and return the state to draw:

```blood
let st = ctx.knob_control(store, 0u32, blood_dsp_ui.layout.rect(20.0f32, 20.0f32, 60.0f32, 60.0f32), false, "Cutoff")
c.fill_circle(50.0f32, 50.0f32, 24.0f32, if st.hovered { look.raised } else { look.surface })
c.fill_circle(50.0f32, 74.0f32 - 48.0f32 * st.norm, 4.0f32, look.mark)
```

| Call | For |
|---|---|
| `knob_control` | Knobs and numbers: vertical drag |
| `slider_h_control`, `slider_v_control` | Sliders and faders: a press jumps |
| `toggle_control`, `pill_control`, `button_control` | Switches, options and buttons |
| `dropdown_control`, `menu_panel_control`, `dropdown_item_control` | Menus |
| `xy_pad_control` | Two parameters on a surface |
| `xy_handle_control` | A point that moves one or two parameters and never jumps |
| `piano_key_control` | One key |
| `custom_control`, `custom_drag_control` | Anything else: clicks, or drags with the position in the rect |

Controls for parameters are Tab stops by themselves. For the others, call one of these right before the control. Each returns what to draw the focus on:

| Call | For |
|---|---|
| `key_stop(kind, id, opt)` | One button or field. Enter and Space send its click |
| `key_list(kind, id, selected, count)` | Rows registered with `opt = row`. The arrow keys send a click on the next row |
| `key_grid(kind, id, count)` | Cells registered with `opt = cell`. Returns the focused cell; the action has `from_key` set |
| `menu_keys(menu_id, count, selected)` | The open menu. Returns the row to highlight |

`UiAction.from_key` tells an action of the keyboard from one of the pointer.

## Retake the pictures

`just widget-shots` builds `docs/widget-gallery` and writes `docs/widgets/`. It needs macOS and `uv`. To add a widget, draw it in `docs/widget-gallery/ui.blood` and add its place to the `SHOTS` table there.
