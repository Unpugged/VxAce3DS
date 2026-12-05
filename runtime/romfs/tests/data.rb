# Marshal / File / Zlib checks against files written by MRI (tools/make_test_data.rb).
$fails = 0
def check(what, ok)
  unless ok
    $fails += 1
    puts "FAIL #{what}"
  end
end

d = load_data('Data/Test.rvdata2')
check 'ints', d['ints'] == [0, 1, -1, 122, 123, -123, -124, 255, 256, -256, 65_535, 65_536, 2**30 - 1, -2**30]
check 'bigs', d['bigs'] == [2**30, -2**30 - 1, 2**31, 2**40 + 5, -(2**64) - 7, 123_456_789_012_345_678_901_234_567_890]
f = d['floats']
check 'floats', f[0] == 0.0 && f[2] == 1.5 && f[3] == -2.25 && f[4] == 0.1 && f[5] == 100.0 &&
                f[6] == 1.0 / 3 && f[7] == 1e-7 && f[8] == Float::INFINITY && f[9] == -Float::INFINITY
check 'strings', d['strings'] == ['', 'abc', 'ゲーム', "nul\0byte"] && d['strings'][2].size == 3
check 'symbols', d[:symbols] == [:foo, :bar, :foo, :日本]
check 'link', d['shared'][0].equal?(d['shared'][1]) && d['shared'][0] == [1, 2, 3]
check 'range', d['range'] == (1..10) && d['xrange'] == (1...5)
check 'hash default', d['hash_default'][:a] == 1 && d['hash_default'][:zzz] == 42
c = d['color']
check 'color', c.is_a?(Color) && c.red == 255 && c.green == 128 && c.blue == 0 && c.alpha == 200
t = d['tone']
check 'tone', t.is_a?(Tone) && t.red == -68 && t.blue == 0 && t.gray == 68
a = d['actor']
check 'actor', a.is_a?(RPG::Actor) && a.id == 1 && a.name == 'エリック' && a.nickname == 'Hero' &&
               a.note == "<tag: 5>\nline 2" && a.equips == [1, 0, 2, 0, 0]
m = d['map']
tb = m.data
check 'table', tb.is_a?(Table) && tb.xsize == 17 && tb.ysize == 13 && tb.zsize == 4 &&
               tb[0, 0, 0] == -300 && tb[1, 0, 0] == -263 && tb[16, 12, 3] == ((17 * 13 * 4 - 1) * 37 % 1000) - 300 &&
               tb[17, 0, 0].nil?
check 'map events', m.events[1].equal?(a) && m.events[2].nil?
check 'flags', d['flags'] == [true, false, nil]
check 'nested', d['nested']['a']['b']['c'] == [[[]]]

# Round trip through our own dump.
bytes = Marshal.dump(d)
d2 = Marshal.load(bytes)
check 'round trip', d2['bigs'] == d['bigs'] && d2['actor'].name == 'エリック' && d2['map'].data[5, 5, 1] == tb[5, 5, 1] &&
                    d2['shared'][0].equal?(d2['shared'][1]) && d2['color'].alpha == 200 && d2['hash_default'][:x] == 42
same = bytes == File.binread('Data/Test.rvdata2')
puts "dump is #{same ? 'byte-identical to' : "#{bytes.size} bytes vs"} MRI's#{same ? '' : " #{File.size('Data/Test.rvdata2')}"}"

# Scripts archive, the way the runtime will boot a game.
scripts = load_data('Data/Scripts.rvdata2')
scripts.each { |_id, _name, code| eval(Zlib::Inflate.inflate(code)) }
check 'scripts', $log == ['script 1 ran', 'double=42', '日本語OK', 'main reached']

# Save-style IO: two objects in one file, read back one at a time.
File.open('test_save.rvdata2', 'wb') do |io|
  Marshal.dump({ header: 1 }, io)
  Marshal.dump([:contents, 2.5], io)
end
File.open('test_save.rvdata2', 'rb') do |io|
  check 'save header', Marshal.load(io) == { header: 1 }
  check 'save contents', Marshal.load(io) == [:contents, 2.5]
end
check 'glob', Dir.glob('test_save*.rvdata2') == ['test_save.rvdata2']
mt = File.mtime('test_save.rvdata2')
puts "mtime: #{mt.inspect} (#{mt.to_i})" unless mt.year >= 2000
check 'mtime', mt.year >= 2000
File.delete('test_save.rvdata2')
check 'deleted', !File.exist?('test_save.rvdata2')

# Deflate (stored) -> inflate, crc32.
s = 'hello ' * 30_000
check 'deflate', Zlib::Inflate.inflate(Zlib::Deflate.deflate(s)) == s
check 'crc32', Zlib.crc32('hello') == 907_060_870

# RPG helpers.
cls = RPG::Class.new
check 'exp curve', cls.exp_for_level(2) > 0 && cls.exp_for_level(10) > cls.exp_for_level(9)
dmg = RPG::UsableItem::Damage.new
dmg.type = 1
dmg.formula = 'a * 4 - b * 2 + v'
check 'damage formula', dmg.eval(10, 3, 1) == 35

puts $fails == 0 ? 'data tests: all passed' : "data tests: #{$fails} failed"
