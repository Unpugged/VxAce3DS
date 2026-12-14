# Comparing with the real RGSS3

Every VX Ace game comes with the original engine, `System/RGSS301.dll`. `run.py` runs a Ruby file in it, so any question
about what RGSS3 or its Ruby (1.9.2) does can be answered by asking it, instead of guessing from documentation:

    python run.py "<game>/System" scenes/drawing.rb > reference.txt

The same file can be run in this runtime (as the game's `Main` script, or from a test build) and the two outputs compared.
In the runtime `VxAceConsole` is defined, which the scripts use to tell which of the two they are in. No part of the engine is
included here.

| Script | What it's for |
|---|---|
| `scenes/drawing.rb` | Pictures of sprites, viewports and planes with tones, colours, flashes, blending, waves, bush depth, zoom and rotation. `IMG <name> <RRGGBB of every second pixel of 320x240>` |
| `scenes/wave_bush.rb` | How far each screen row of a waving sprite moves, and where its bush part starts |
| `scenes/blur.rb` | `Bitmap#blur` and `#radial_blur`, pixel by pixel |
| `scenes/methods.rb` | Every class, method and constant there is |

What it showed that isn't in the manual:

- A viewport's tone (grey included), colour and flash change everything already on the screen inside its area, also what
  belongs to other viewports below it.
- `Sprite#wave_*`: the picture moves in strips that end at every 8th line of the screen. A strip moves by
  `sin(phase + 360 * distance from the sprite's top / wave_length) * wave_amp`, rounded. `update` adds
  `wave_speed / wave_length` degrees to the phase.
- `Sprite#bush_depth` counts screen pixels, so a zoomed sprite doesn't sink deeper.
- A sprite with a zoom of 0 or less isn't drawn.
- `Bitmap#blur` is one 3x3 average with the edge pixels repeated. `radial_blur(angle, n)` averages `n` copies turned evenly
  from `-angle/2` to `angle/2` around the middle, with the picture continuing mirrored past its edges.
