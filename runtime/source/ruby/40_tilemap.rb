# Tilemap#bitmaps: an array-like object whose assignments reach the C tilemap.
class Tilemap
  class BitmapArray
    def initialize(tilemap); @tilemap = tilemap; end
    def [](i); @tilemap.__get_bitmap(i); end
    def []=(i, bitmap); @tilemap.__set_bitmap(i, bitmap); end
  end

  def bitmaps
    @__bitmap_array ||= BitmapArray.new(self)
  end
end
