# What map zoom (rgss/zoom.c) asks the game's own objects. Anything that raises here counts as "don't know".
module VxZoom
  class << self
    # [x, y of the player on the screen, the map's id, whether the camera follows the player]
    def focus
      pl, map = $game_player, $game_map
      return nil unless pl && map
      [pl.screen_x, pl.screen_y - 16, map.map_id, follows?(pl, map)]
    end

    # Whether the map is scrolled to where RPG Maker puts it for this player: the player in the middle, but
    # never past the map's edge. Otherwise an event has moved the camera.
    def follows?(pl, map)
      tw, th = Graphics.width / 32.0, Graphics.height / 32.0
      near?(map.display_x, pl.real_x - (tw - 1) / 2, map.width - tw, map.loop_horizontal?) &&
        near?(map.display_y, pl.real_y - (th - 1) / 2, map.height - th, map.loop_vertical?)
    end

    def near?(at, want, last, loops)
      return true if loops || last <= 0   # a map that fits on the screen has no camera to move; games place it as they like
      want = last if want > last
      want = 0 if want < 0
      (at - want).abs < 1.5
    end

    # Whether a sprite belongs to the map. fresh: it just appeared, while the map was already showing.
    def on_map?(sprite, fresh)
      return false unless Object.const_defined?(:Game_CharacterBase)
      return true if sprite.instance_variables.any? { |n| Game_CharacterBase === sprite.instance_variable_get(n) }
      return false unless fresh && $game_map && sprite.bitmap
      x, y = sprite.x, sprite.y
      return true if at?($game_player, x, y)
      $game_map.events.each_value { |e| return true if at?(e, x, y) }
      false
    end

    def at?(char, x, y)
      (char.screen_x - x).abs <= 4 && (char.screen_y - y).abs <= 48
    end
  end
end
