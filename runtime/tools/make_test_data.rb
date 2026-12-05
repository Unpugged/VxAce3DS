# Writes Marshal test files into runtime/romfs/Data with real (MRI) Ruby, for the 3DS-side
# test in romfs/tests/data.rb. Run with the portable Ruby: tools\ruby\bin\ruby.exe tools\make_test_data.rb
require 'zlib'

# RGSS's built-in types, dumped the way RGSS3 dumps them.
class Color
  def initialize(r, g, b, a = 255) = (@v = [r, g, b, a].map(&:to_f))
  def _dump(_) = @v.pack('E4')
end

class Tone
  def initialize(r, g, b, gray = 0) = (@v = [r, g, b, gray].map(&:to_f))
  def _dump(_) = @v.pack('E4')
end

class Table
  def initialize(x, y = 1, z = 1)
    @dim = 1 + (y > 1 ? 1 : 0) + (z > 1 ? 1 : 0)
    @x, @y, @z = x, y, z
    @data = Array.new(x * y * z) { |i| (i * 37 % 1000) - 300 }
  end
  def _dump(_) = [@dim, @x, @y, @z, @data.size].pack('V5') + @data.pack('v*')
end

module RPG
  class BaseItem
    attr_accessor :id, :name, :note, :features
  end
  class Actor < BaseItem
    attr_accessor :nickname, :equips
  end
  class Map
    attr_accessor :width, :height, :data, :events
  end
end

out = File.expand_path('../romfs/Data', __dir__)
Dir.mkdir(out) unless Dir.exist?(out)

shared = [1, 2, 3]
actor = RPG::Actor.new
actor.id = 1
actor.name = 'エリック'          # UTF-8 text survives
actor.nickname = 'Hero'
actor.note = "<tag: 5>\nline 2"
actor.equips = [1, 0, 2, 0, 0]
actor.features = []
map = RPG::Map.new
map.width, map.height = 17, 13
map.data = Table.new(17, 13, 4)
map.events = { 1 => actor, 2 => nil }

hash_with_default = Hash.new(42)
hash_with_default[:a] = 1

data = {
  'ints' => [0, 1, -1, 122, 123, -123, -124, 255, 256, -256, 65_535, 65_536, 2**30 - 1, -2**30],
  'bigs' => [2**30, -2**30 - 1, 2**31, 2**40 + 5, -(2**64) - 7, 123_456_789_012_345_678_901_234_567_890],
  'floats' => [0.0, -0.0, 1.5, -2.25, 0.1, 100.0, 1.0 / 3, 1e-7, Float::INFINITY, -Float::INFINITY],
  'strings' => ['', 'abc', 'ゲーム', "nul\0byte"],
  :symbols => [:foo, :bar, :foo, :日本],
  'shared' => [shared, shared],          # same object twice -> one '@' link
  'range' => (1..10),
  'xrange' => (1...5),
  'hash_default' => hash_with_default,
  'color' => Color.new(255, 128, 0, 200),
  'tone' => Tone.new(-68, -68, 0, 68),
  'actor' => actor,
  'map' => map,
  'flags' => [true, false, nil],
  'nested' => { 'a' => { 'b' => { 'c' => [[[]]] } } }
}
File.binwrite(File.join(out, 'Test.rvdata2'), Marshal.dump(data))

# Same layout as a game's Scripts.rvdata2: [id, name, zlib(code)].
scripts = [
  ['Greeting', "$log = []\n$log << 'script 1 ran'\n"],
  ['Class', "class Thing\n  def initialize(n) = (@n = n)\n  def double = @n * 2\nend\n$log << \"double=\#{Thing.new(21).double}\"\n"],
  ['Japanese', "# コメント\n$log << '日本語OK'\n"],
  ['', ''],
  ['Main', "$log << 'main reached'\n"]
]
File.binwrite(File.join(out, 'Scripts.rvdata2'),
              Marshal.dump(scripts.each_with_index.map { |(n, c), i| [10_000 + i, n, Zlib::Deflate.deflate(c)] }))

puts Dir.children(out).map { |f| "#{f}  #{File.size(File.join(out, f))} bytes" }
