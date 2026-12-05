# Runtime test scene (compiled on the 3DS from source; the converter will ship main.mrb instead).
puts "Sprite test: #{Graphics.width}x#{Graphics.height}"

bg = Sprite.new
bg.bitmap = Bitmap.new('Graphics/Titles1/TestBack')

# Characters inside a clipped viewport, zoomed 2x, walking through their frames.
vp = Viewport.new(300, 230, 220, 110)
vp.z = 50
sheet = Bitmap.new('Graphics/Characters/TestChar')
chars = 4.times.map do |i|
  s = Sprite.new(vp)
  s.bitmap = sheet
  s.src_rect.set(i * 24, 0, 24, 32)
  s.x = i * 56
  s.y = 20
  s.zoom_x = s.zoom_y = 2
  s.mirror = i.odd?
  s
end

# Wider than one 512px texture: scrolls across the seam.
wide = Sprite.new
wide.bitmap = Bitmap.new('Graphics/Pictures/Wide')
wide.y = 360
wide.z = 10
wide.opacity = 200

# Generated bitmap, rotating around its centre.
spin = Sprite.new
spin.bitmap = Bitmap.new(64, 64)
spin.bitmap.fill_rect(0, 0, 64, 64, Color.new(255, 200, 0))
spin.bitmap.clear_rect(8, 8, 48, 48)
spin.bitmap.gradient_fill_rect(16, 16, 32, 32, Color.new(255, 0, 0), Color.new(0, 0, 255), true)
spin.x = spin.y = 130
spin.ox = spin.oy = 32
spin.z = 20

# Additive blending + color tint.
glow = Sprite.new
glow.bitmap = Bitmap.new(80, 80)
glow.bitmap.fill_rect(0, 0, 80, 80, Color.new(0, 90, 160))
glow.x = 400
glow.y = 60
glow.z = 30
glow.blend_type = 1

frame = 0
start = Time.now
loop do
  Graphics.update
  Input.update
  frame += 1

  spin.angle = frame * 3
  wide.x = -((frame * 3) % 700)
  chars.each { |s| s.src_rect.y = (frame / 12 % 4) * 32 }
  vp.ox = (Math.sin(frame / 40.0) * 60).to_i
  glow.color.set(255, 255, 255, (Math.sin(frame / 20.0) * 127 + 128).to_i)

  case frame
  when 150
    Graphics.freeze
    bg.mirror = true
    Graphics.transition(45)
    puts 'transition done (background mirrored)'
  when 240
    vp.tone.set(80, -40, -40)
    vp.flash(Color.new(255, 255, 255, 200), 30)
    puts 'viewport tone + flash'
  end
  vp.update

  if frame % 120 == 0
    fps = frame / (Time.now - start)
    puts format('frame %d  %.1f fps', frame, fps)
  end
end
