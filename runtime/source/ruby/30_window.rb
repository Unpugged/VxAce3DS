# RGSS3 Window and Plane, built from Sprites and Bitmaps.
# Properties only store values; every live object is synced to its sprites right before
# each frame is drawn (see the Graphics wrappers at the bottom), so changes made through
# mutable objects (window.cursor_rect.set(...), window.tone.red = ...) are picked up too.

class Module
  unless method_defined?(:private_method_defined?)
    def private_method_defined?(name)
      private_instance_methods(true).include?(name.to_sym)
    rescue NoMethodError
      false
    end
  end
end

class Window
  @@live = []

  def self.__sync_all
    @@live.each(&:__sync)
  end

  attr_reader :__x, :__y, :__ox, :__oy, :__padding_bottom, :__active, :__visible, :__arrows_visible, :__pause
  attr_writer :__x, :__y, :__ox, :__oy, :__padding_bottom, :__active, :__visible, :__arrows_visible, :__pause
  alias_method :x, :__x
  alias_method :x=, :__x=
  alias_method :y, :__y
  alias_method :y=, :__y=
  alias_method :ox, :__ox
  alias_method :ox=, :__ox=
  alias_method :oy, :__oy
  alias_method :oy=, :__oy=
  alias_method :padding_bottom, :__padding_bottom
  alias_method :padding_bottom=, :__padding_bottom=
  alias_method :active, :__active
  alias_method :active=, :__active=
  alias_method :visible, :__visible
  alias_method :visible=, :__visible=
  alias_method :arrows_visible, :__arrows_visible
  alias_method :arrows_visible=, :__arrows_visible=
  alias_method :pause, :__pause
  alias_method :pause=, :__pause=
  attr_reader :__windowskin, :__contents, :__viewport, :__width, :__height, :__z, :__padding, :__opacity, :__back_opacity, :__contents_opacity, :__openness, :__tone, :__cursor_rect
  alias_method :windowskin, :__windowskin
  alias_method :contents, :__contents
  alias_method :viewport, :__viewport
  alias_method :width, :__width
  alias_method :height, :__height
  alias_method :z, :__z
  alias_method :padding, :__padding
  alias_method :opacity, :__opacity
  alias_method :back_opacity, :__back_opacity
  alias_method :contents_opacity, :__contents_opacity
  alias_method :openness, :__openness
  alias_method :tone, :__tone
  alias_method :cursor_rect, :__cursor_rect

  def initialize(*args)
    args = args[0..3] if args.size >= 4
    x, y, w, h = args.size == 4 ? args : [0, 0, 0, 0]
    @__x, @__y, @__width, @__height = x.to_i, y.to_i, w.to_i, h.to_i
    @__z = 100
    @__ox = @__oy = 0
    @__padding = @__padding_bottom = 12
    @__opacity, @__back_opacity, @__contents_opacity, @__openness = 255, 192, 255, 255
    @__tone = Tone.new
    @__cursor_rect = Rect.new
    @__active = @__visible = @__arrows_visible = true
    @__pause = false
    @__windowskin = nil
    @__contents = Bitmap.new(1, 1)
    @__viewport = nil
    @__count = 0
    @__disposed = false
    # Creation order sets the draw order between sprites of equal z.
    @__bg = Sprite.new
    @__frame = Sprite.new
    @__cursor = Sprite.new
    @__content_sp = Sprite.new
    @__arrows = Array.new(4) { Sprite.new }
    @__pause_sp = Sprite.new
    @__sprites = [@__bg, @__frame, @__cursor, @__content_sp, *@__arrows, @__pause_sp]
    @__shape_key = @__cursor_key = nil
    @@live << self
  end

  def dispose
    return if @__disposed
    @__disposed = true
    @@live.delete(self)
    [@__bg, @__frame, @__cursor].each { |s| s.bitmap.dispose if s.bitmap }
    @__sprites.each(&:dispose)
  end

  def disposed? = @__disposed

  def windowskin=(b)
    @__windowskin = b
  end

  def contents=(b)
    @__contents = b
  end

  def viewport=(v)
    @__viewport = v
    @__sprites.each { |s| s.viewport = v }
  end

  def width=(v)
    @__width = v.to_i
  end

  def height=(v)
    @__height = v.to_i
  end

  def z=(v)
    @__z = v.to_i
  end

  def padding=(v)
    @__padding = @__padding_bottom = v.to_i
  end

  def opacity=(v); @__opacity = v.to_i.clamp(0, 255); end
  def back_opacity=(v); @__back_opacity = v.to_i.clamp(0, 255); end
  def contents_opacity=(v); @__contents_opacity = v.to_i.clamp(0, 255); end
  def openness=(v); @__openness = v.to_i.clamp(0, 255); end

  def tone=(t)
    @__tone.set(t)
  end

  def cursor_rect=(r)
    @__cursor_rect.set(r)
  end

  def open? = @__openness == 255
  def close? = @__openness == 0

  def move(x, y, width, height)
    @__x, @__y, @__width, @__height = x.to_i, y.to_i, width.to_i, height.to_i
  end

  def update
    @__count += 1
  end

  # --- drawing ---------------------------------------------------------------------------

  def __sync
    return if @__disposed
    unless @__visible && @__width > 0 && @__height > 0
      @__sprites.each { |s| s.visible = false }
      return
    end
    skin = @__windowskin
    skin = nil if skin && skin.disposed?
    key = [skin.object_id, @__width, @__height]
    __rebuild_shape(skin) if key != @__shape_key
    @__shape_key = key

    # Opening/closing squashes the window toward its vertical center.
    open_h = @__height * @__openness / 255
    oy = (@__height - open_h) / 2
    zoom = @__openness / 255.0
    [[@__bg, 2], [@__frame, 0]].each do |s, inset|
      s.visible = @__openness > 0 && !s.bitmap.nil?
      s.x = @__x + inset
      s.y = @__y + oy + (inset * zoom).to_i
      s.z = @__z
      s.zoom_y = zoom
    end
    @__bg.opacity = @__back_opacity * @__opacity / 255
    @__bg.tone = @__tone
    @__frame.opacity = @__opacity

    inner = @__openness == 255
    vw = @__width - @__padding * 2
    vh = @__height - @__padding - @__padding_bottom
    __sync_cursor(skin, inner, vw, vh)

    c = @__contents
    c = nil if c && c.disposed?
    @__content_sp.visible = inner && !c.nil? && vw > 0 && vh > 0
    if @__content_sp.visible
      @__content_sp.bitmap = c
      @__content_sp.x = @__x + @__padding
      @__content_sp.y = @__y + @__padding
      @__content_sp.z = @__z
      @__content_sp.src_rect = Rect.new(@__ox, @__oy, vw, vh)
      @__content_sp.opacity = @__contents_opacity
    end

    __sync_arrows(skin, inner, c, vw, vh)
    __sync_pause(skin, inner)
  end

  def __rebuild_shape(skin)
    [@__bg, @__frame].each do |s|
      s.bitmap.dispose if s.bitmap
      s.bitmap = nil
    end
    return unless skin
    w, h = @__width, @__height
    if w > 4 && h > 4
      bg = Bitmap.new(w - 4, h - 4)
      bg.stretch_blt(bg.rect, skin, Rect.new(0, 0, 64, 64))
      __tile(bg, Rect.new(0, 0, w - 4, h - 4), skin, Rect.new(0, 64, 64, 64))
      @__bg.bitmap = bg
    end
    fr = Bitmap.new(w, h)
    # Edges first (tiled), then the 16x16 corners on top.
    __tile(fr, Rect.new(16, 0, w - 32, 16), skin, Rect.new(80, 0, 32, 16))
    __tile(fr, Rect.new(16, h - 16, w - 32, 16), skin, Rect.new(80, 48, 32, 16))
    __tile(fr, Rect.new(0, 16, 16, h - 32), skin, Rect.new(64, 16, 16, 32))
    __tile(fr, Rect.new(w - 16, 16, 16, h - 32), skin, Rect.new(112, 16, 16, 32))
    fr.blt(0, 0, skin, Rect.new(64, 0, 16, 16))
    fr.blt(w - 16, 0, skin, Rect.new(112, 0, 16, 16))
    fr.blt(0, h - 16, skin, Rect.new(64, 48, 16, 16))
    fr.blt(w - 16, h - 16, skin, Rect.new(112, 48, 16, 16))
    @__frame.bitmap = fr
  end

  # Repeat src across dst (clipping the last row and column).
  def __tile(dest, dst, skin, src)
    return if dst.width <= 0 || dst.height <= 0
    y = 0
    while y < dst.height
      th = [src.height, dst.height - y].min
      x = 0
      while x < dst.width
        tw = [src.width, dst.width - x].min
        dest.blt(dst.x + x, dst.y + y, skin, Rect.new(src.x, src.y, tw, th))
        x += tw
      end
      y += th
    end
  end

  def __sync_cursor(skin, inner, vw, vh)
    cr = @__cursor_rect
    if !inner || skin.nil? || cr.width <= 0 || cr.height <= 0
      @__cursor.visible = false
      return
    end
    key = [skin.object_id, cr.width, cr.height]
    if key != @__cursor_key
      @__cursor.bitmap.dispose if @__cursor.bitmap
      @__cursor.bitmap = __cursor_bitmap(skin, cr.width, cr.height)
      @__cursor_key = key
    end
    # Clip the cursor to the window's inner area.
    cx = cr.x - @__ox
    cy = cr.y - @__oy
    sx = cx < 0 ? -cx : 0
    sy = cy < 0 ? -cy : 0
    sw = [cr.width - sx, vw - (cx + sx)].min
    sh = [cr.height - sy, vh - (cy + sy)].min
    if sw <= 0 || sh <= 0
      @__cursor.visible = false
      return
    end
    @__cursor.visible = true
    @__cursor.src_rect = Rect.new(sx, sy, sw, sh)
    @__cursor.x = @__x + @__padding + cx + sx
    @__cursor.y = @__y + @__padding + cy + sy
    @__cursor.z = @__z
    # The cursor of the active window pulses.
    if @__active
      t = @__count % 40
      @__cursor.opacity = 255 - (t < 20 ? t : 40 - t) * 6
    else
      @__cursor.opacity = 160
    end
    @__cursor.opacity = @__cursor.opacity * @__contents_opacity / 255
  end

  # 32x32 skin cell at (64,64): 8px corners, stretched edges and middle.
  def __cursor_bitmap(skin, w, h)
    b = Bitmap.new(w, h)
    b.stretch_blt(Rect.new(8, 8, w - 16, h - 16), skin, Rect.new(72, 72, 16, 16)) if w > 16 && h > 16
    b.stretch_blt(Rect.new(8, 0, w - 16, 8), skin, Rect.new(72, 64, 16, 8)) if w > 16
    b.stretch_blt(Rect.new(8, h - 8, w - 16, 8), skin, Rect.new(72, 88, 16, 8)) if w > 16
    b.stretch_blt(Rect.new(0, 8, 8, h - 16), skin, Rect.new(64, 72, 8, 16)) if h > 16
    b.stretch_blt(Rect.new(w - 8, 8, 8, h - 16), skin, Rect.new(88, 72, 8, 16)) if h > 16
    b.blt(0, 0, skin, Rect.new(64, 64, 8, 8))
    b.blt(w - 8, 0, skin, Rect.new(88, 64, 8, 8))
    b.blt(0, h - 8, skin, Rect.new(64, 88, 8, 8))
    b.blt(w - 8, h - 8, skin, Rect.new(88, 88, 8, 8))
    b
  end

  ARROWS = [
    # src rect in the skin, position as [x fraction, y fraction, dx, dy]
    [Rect.new(88, 16, 16, 8), 0.5, 0.0, -8, 4],   # up
    [Rect.new(88, 40, 16, 8), 0.5, 1.0, -8, -12], # down
    [Rect.new(80, 24, 8, 16), 0.0, 0.5, 4, -8],   # left
    [Rect.new(104, 24, 8, 16), 1.0, 0.5, -12, -8] # right
  ]

  def __sync_arrows(skin, inner, c, vw, vh)
    show = inner && skin && c && @__arrows_visible
    need = show ? [@__oy > 0, c.height - @__oy > vh, @__ox > 0, c.width - @__ox > vw] : [false] * 4
    @__arrows.each_with_index do |s, i|
      s.visible = need[i]
      next unless need[i]
      src, fx, fy, dx, dy = ARROWS[i]
      s.bitmap = skin
      s.src_rect = src
      s.x = @__x + (@__width * fx).to_i + dx
      s.y = @__y + (@__height * fy).to_i + dy
      s.z = @__z
      s.opacity = @__opacity
    end
  end

  def __sync_pause(skin, inner)
    @__pause_sp.visible = inner && skin && @__pause
    return unless @__pause_sp.visible
    f = (@__count / 8) % 4
    @__pause_sp.bitmap = skin
    @__pause_sp.src_rect = Rect.new(96 + (f % 2) * 16, 64 + (f / 2) * 16, 16, 16)
    @__pause_sp.x = @__x + @__width / 2 - 8
    @__pause_sp.y = @__y + @__height - 16
    @__pause_sp.z = @__z
    @__pause_sp.opacity = @__opacity
  end
end

# A bitmap repeated across the screen (or viewport). The sprite shows a window into a
# bitmap pre-tiled to one screen plus one tile, so scrolling only moves src_rect.
class Plane
  @@live = []

  def self.__sync_all
    @@live.each(&:__sync)
  end

  attr_reader :__bitmap, :__viewport, :__z, :__ox, :__oy, :__zoom_x, :__zoom_y
  alias_method :bitmap, :__bitmap
  alias_method :viewport, :__viewport
  alias_method :z, :__z
  alias_method :ox, :__ox
  alias_method :oy, :__oy
  alias_method :zoom_x, :__zoom_x
  alias_method :zoom_y, :__zoom_y
  attr_reader :__visible
  attr_writer :__visible
  alias_method :visible, :__visible
  alias_method :visible=, :__visible=

  def initialize(viewport = nil)
    @__sprite = Sprite.new(viewport)
    @__viewport = viewport
    @__bitmap = nil
    @__tiled = nil
    @__tiled_key = nil
    @__z = 0
    @__ox = @__oy = 0
    @__zoom_x = @__zoom_y = 1.0
    @__visible = true
    @__disposed = false
    @@live << self
  end

  def dispose
    return if @__disposed
    @__disposed = true
    @@live.delete(self)
    @__tiled.dispose if @__tiled
    @__sprite.dispose
  end

  def disposed? = @__disposed

  def bitmap=(b)
    @__bitmap = b
  end

  def viewport=(v)
    @__viewport = v
    @__sprite.viewport = v
  end

  def z=(v)
    @__z = v.to_i
    @__sprite.z = @__z
  end

  def ox=(v); @__ox = v; end
  def oy=(v); @__oy = v; end
  def zoom_x=(v); @__zoom_x = v.to_f; end
  def zoom_y=(v); @__zoom_y = v.to_f; end

  %w[opacity blend_type color tone].each do |name|
    define_method(name) { @__sprite.send(name) }
    define_method("#{name}=") { |v| @__sprite.send("#{name}=", v) }
  end

  def __sync
    return if @__disposed
    b = @__bitmap
    b = nil if b && b.disposed?
    if !@__visible || b.nil? || b.width <= 0 || b.height <= 0 || @__zoom_x <= 0 || @__zoom_y <= 0
      @__sprite.visible = false
      return
    end
    if @__viewport
      r = @__viewport.rect
      sw, sh = r.width, r.height
    else
      sw, sh = Graphics.width, Graphics.height
    end
    # Area in bitmap pixels needed to cover the screen at this zoom.
    vw = (sw / @__zoom_x).ceil
    vh = (sh / @__zoom_y).ceil
    key = [b.object_id, vw, vh]
    if key != @__tiled_key
      @__tiled.dispose if @__tiled
      tw = ((vw + b.width * 2 - 1) / b.width) * b.width
      th = ((vh + b.height * 2 - 1) / b.height) * b.height
      @__tiled = Bitmap.new(tw, th)
      y = 0
      while y < th
        x = 0
        while x < tw
          @__tiled.blt(x, y, b, b.rect)
          x += b.width
        end
        y += b.height
      end
      @__tiled_key = key
      @__sprite.bitmap = @__tiled
    end
    sx = (@__ox / @__zoom_x).to_i % b.width
    sy = (@__oy / @__zoom_y).to_i % b.height
    @__sprite.src_rect = Rect.new(sx, sy, vw, vh)
    @__sprite.zoom_x = @__zoom_x
    @__sprite.zoom_y = @__zoom_y
    @__sprite.visible = true
  end
end

# Bring every Window and Plane up to date before a frame is drawn or captured.
class << Graphics
  %i[update wait fadeout fadein freeze transition snap_to_bitmap].each do |name|
    alias_method :"__vx_#{name}", name
    define_method(name) do |*args|
      Window.__sync_all
      Plane.__sync_all
      send(:"__vx_#{name}", *args)
    end
  end
end
