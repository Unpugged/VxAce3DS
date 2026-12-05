# Graphics.play_movie: plays Movies/<name>.vxm (frames) with Movies/<name>.ogg (sound).
# The clock is the audio stream when there is one, so frames are dropped rather than the
# sound drifting when decoding can't keep up. B skips, like the PC version's cancel key.
module Graphics
  def self.play_movie(name)
    movie = Movie.open(name.to_s)
    unless movie
      @__missing_movies ||= {}
      unless @__missing_movies[name]
        puts "play_movie(#{name}): no converted movie (.vxm) found, skipping"
        @__missing_movies[name] = true
      end
      return
    end

    transition(0)
    old_brightness = brightness
    self.brightness = 255
    sw, sh = width, height
    mw, mh = movie.width, movie.height

    back = Sprite.new
    back.bitmap = Bitmap.new(sw, sh)
    back.bitmap.fill_rect(0, 0, sw, sh, Color.new(0, 0, 0))
    back.z = 0x7ffffff0

    frame = Sprite.new
    frame.bitmap = Bitmap.new(mw, mh)
    zoom = [sw.to_f / mw, sh.to_f / mh].min
    frame.zoom_x = frame.zoom_y = zoom
    frame.x = ((sw - mw * zoom) / 2).round
    frame.y = ((sh - mh * zoom) / 2).round
    frame.z = 0x7ffffff1

    fps = movie.fps
    count = movie.frame_count
    has_audio = Audio.__movie_play(name.to_s.sub(/\.(ogv|vxm)\z/i, ''))
    t = 0.0
    last_ms = __ms
    shown = -1
    begin
      loop do
        # Follow the sound while it plays; after it ends (or with none) run on the clock.
        now = __ms
        pos = has_audio && Audio.__movie_pos
        t = pos ? pos : t + (now - last_ms) / 1000.0
        last_ms = now
        idx = (t * fps).floor
        break if idx >= count
        if idx != shown
          movie.decode(frame.bitmap, idx)
          shown = idx
        end
        update
        Input.update
        break if Input.trigger?(:B)
      end
    ensure
      Audio.__movie_stop
      movie.dispose
      frame.bitmap.dispose
      frame.dispose
      back.bitmap.dispose
      back.dispose
      self.brightness = old_brightness
    end
    nil
  end
end
