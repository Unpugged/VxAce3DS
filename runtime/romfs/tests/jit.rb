# Everything the compiler translates, run often enough to be compiled, with changes of types, methods and constants midway.
$n = 0
def t(name)
  r = begin; yield; rescue => e; "#{e.class}: #{e.message}"; end
  $n += 1
  puts "T #{$n} #{name}: #{r.inspect}"
end
R = 400
class Base
  attr_reader :x, :y, :never
  attr_accessor :z
  def initialize(x, y) @x = x; @y = y; @z = nil end
  def sum; @x + @y; end
  def poly(o) o.sum end
  def inc(by) @x += by; self end
  def opt(a, b = a + 1, c = b * 2) [a, b, c] end
  def rest(a, *r) [a, r] end
  def kw(a, k: 5, j: a) [a, k, j] end
  def post(a, *r, z) [a, r, z] end
  def blk(a, &b) b ? b.call(a) : :none end
  def y1; yield 1; end
  def y2; yield 1, 2; end
  def y3; yield [3, 4]; end
  def missing_iv; @nothing; end
  def eqs(a, b) [a == b, a != b, a < b, a <= b, a > b, a >= b] end
  def sup(a) a + 1 end
  def sup_b(a) yield(a) + 1 end
  def ens(a) begin; return a; ensure; $ens = ($ens || 0) + 1; end end
  def self.make(a) new(a, a) end
  protected def prot; 7; end
  private def priv; 8; end
  public
  def callprot(o) o.prot end
  def callpriv; priv; end
end
class Kid < Base
  def sup(a) super(a) * 2 end
  def sup_b(a) super(a) { |q| yield(q) * 3 } end
  def opt(a, b = 9) super end
  def sum; super + 100; end
end
class Other; def sum; "other"; end; end
def rep(n = R) r = nil; i = 0; while i < n; r = yield(i); i += 1; end; r end

t("loop") { s = 0; i = 0; while i < 5000; s += i * 2 - 1; i += 1; end; s }
t("neg") { s = 0; i = 2000; until i < -2000; s -= i; i -= 3; end; [s, i] }
t("intover") { a = 1; rep(100) { a = a * 3 + 1 }; a }
t("edge") { r = []; [1073741823, 1073741822, -1073741824, 2147483647, -2147483648].each { |v| rep { |i| r[0] = v + 1; r[1] = v - 1; r[2] = v * 2; r[3] = v + v; r[4] = v - (-v) }; r << r[0, 5] if r.size < 40 }; r.flatten.first(30) }
t("mul") { a = 0; rep { |i| a += (i * 46341) * (i - 200) }; a }
t("float") { s = 0.0; rep { |i| s += i * 0.5; s -= 1; s = s * 1.001; s = s / 1.01 }; (s * 1000).round }
t("floatcmp") { c = 0; rep { |i| f = i / 2.0; c += 1 if f < 50; c += 1 if f >= 50.0; c += 1 if 3 == f; c += 1 if f == 3; c += 1 if 10 > f; c += 1 if f <= 7.5 }; c }
t("nan") { n = 0.0 / 0.0; c = 0; rep { c += 1 if n == n; c += 1 if n < 1; c += 2 if n != n }; c }
t("div") { s = 0; rep { |i| s += (i - 200) / 7; s += i % 5; s += 7.0 / (i + 1) > 1 ? 1 : 0 }; s }
t("div0") { rep { |i| 5 / (300 - i) } }
t("str") { s = ""; rep(300) { |i| s = s + "a"; s = s[1, 100] if s.size > 100 }; s.size }
t("strbuild") { a = nil; rep { |i| a = "v#{i}:#{i * 2}" }; a }
t("freeze") { ids = {}; rep { ids["abc".freeze.object_id] = 1 }; [ids.size, "abc".freeze.frozen?] }
t("strmut") { r = nil; rep { r = "q"; r << "w" }; r }
b = Base.new(3, 4); k = Kid.new(5, 6); o = Other.new
t("attr") { s = 0; rep { |i| s += b.x + k.y; b.z = i; s += b.z }; [s, b.never] }
t("attrnil") { rep { |i| i < 350 ? b.x : nil.x } }
t("poly") { r = []; rep { |i| q = [b, k, o][i % 3]; r[i % 3] = b.poly(q) }; r }
t("ivset") { c = Base.new(0, 0); rep { |i| c.inc(i) }; c.x }
t("ivnil") { rep { b.missing_iv } }
t("frozen") { c = Base.new(1, 2).freeze; rep { |i| i < 300 ? c.sum : c.inc(1) } }
t("frozenw") { c = Base.new(1, 2).freeze; rep { |i| c.z = 1 } }
t("opt") { r = nil; rep { r = [b.opt(1), b.opt(1, 5), b.opt(1, 5, 6)] }; r }
t("rest") { r = nil; rep { r = [b.rest(1), b.rest(1, 2, 3), b.post(1, 2), b.post(1, 2, 3, 4)] }; r }
t("kw") { r = nil; rep { r = [b.kw(1), b.kw(1, k: 3), b.kw(2, j: 1, k: 0)] }; r }
t("kwbad") { rep { |i| i < 350 ? b.kw(1) : b.kw(1, q: 3) } }
t("splat") { r = nil; a = [1, 2, 3]; rep { r = [b.rest(*a), b.opt(*a)] }; r }
t("argerr") { rep { |i| i < 390 ? b.sup(1) : b.sup } }
t("argerr2") { rep { |i| i < 390 ? b.sup(1) : b.sup(1, 2) } }
t("argerrc") { rep { |i| i < 390 ? [1].push(1) : [1].first(1, 2) } }
t("blk") { r = nil; rep { r = [b.blk(1), b.blk(2) { |q| q * 5 }] }; r }
t("yield") { r = nil; rep { r = [b.y1 { |a| a }, b.y1 { |a, c| [a, c] }, b.y2 { |a| a }, b.y2 { |a, c| a + c }, b.y3 { |a, c| a * c }, b.y3 { |a| a }, b.y2 { |a, *c| c }] }; r }
t("noblk") { rep { |i| i < 390 ? b.y1 { 1 } : b.y1 } }
t("eqs") { r = nil; rep { r = [b.eqs(1, 2), b.eqs(2, 2), b.eqs(1.5, 1), b.eqs(1, 1.0), b.eqs("a", "b")] }; r }
t("eqmix") { r = nil; rep { r = [nil == false, nil == nil, :a == :a, :a == :b, :a == "a", "a" == "a", [1] == [1], b == b, b == k, true == 1, 1 == nil, 1 != nil, nil != 1, "a" != "a"] }; r }
t("cmperr") { rep { |i| i < 390 ? b.eqs(1, 2) : b.eqs(1, nil) } }
t("super") { r = nil; rep { r = [k.sup(4), k.opt(1), k.opt(1, 2), k.sum, k.sup_b(2) { |q| q + 1 }] }; r }
t("ensure") { $ens = 0; r = nil; rep { r = b.ens(3) }; [r, $ens] }
t("prot") { r = nil; rep { r = [b.callprot(k), b.callpriv] }; r }
t("prot2") { rep { |i| i < 390 ? b.callpriv : b.prot } }
t("priv2") { rep { |i| i < 390 ? b.callpriv : b.priv } }
t("new") { r = nil; rep { |i| r = Base.make(i).sum }; r }
t("rescue") { c = 0; rep { |i| begin; raise ArgumentError, "x" if i % 3 == 0; c += 1; rescue ArgumentError => e; c += 10; ensure; c += 100; end }; c }
def deep(n) n == 0 ? raise("deep") : deep(n - 1) end
t("raise") { c = 0; rep { |i| begin; deep(i % 20); rescue => e; c += e.message.size; end }; c }
t("retry") { c = 0; rep(50) { n = 0; begin; n += 1; raise "x" if n < 5; c += n; rescue; retry; end }; c }
def fib(n) n < 2 ? n : fib(n - 1) + fib(n - 2) end
t("fib") { fib(17) }
def forever(n) forever(n + 1) end
t("stack") { begin; forever(0); rescue SystemStackError => e; "ok"; end }
t("again") { fib(12) }
t("break") { r = []; rep { |i| r = [1, 2, 3, 4].each { |v| break v * 10 if v == 3 } }; r }
def find(a) a.each { |v| return v if v > 2 }; nil end
t("retblk") { rep { |i| find([1, 2, i]) } }
t("next") { r = nil; rep { r = [1, 2, 3].map { |v| next 0 if v == 2; v } }; r }
t("nestclos") { s = 0; rep { |i| [1, 2].each { |a| [3, 4].each { |c| s += a * c + i } } }; s }
t("lambda") { l = lambda { |a, q = 2| a * q }; p2 = proc { |a, q| [a, q] }; r = nil; rep { r = [l.call(3), l.(3, 4), l[5], p2.call(1), p2.call([1, 2]), p2.call(1, 2, 3)] }; r }
t("lambdaerr") { l = lambda { |a| a }; rep { |i| i < 390 ? l.call(1) : l.call } }
def counter; c = 0; [lambda { c += 1 }, lambda { c }] end
t("escape") { i, g = counter; rep { i.call }; g.call }
t("gv") { $g1 = 0; rep { |i| $g1 += i; $undefined_gv }; [$g1, $undefined_gv] }
class CV; @@c = 0; def up; @@c += 1; end; end
t("cv") { c = CV.new; rep { c.up }; c.up }
module M; K = 1; module N; K2 = 5; def self.k; [K, K2, M::K, M::N::K2] end end end
t("const") { r = nil; rep { r = M::N.k }; r }
t("constchg") { rep { M::N.k }; M.send(:remove_const, :K); M.const_set(:K, 77); M::N.k }
t("constmiss") { rep { |i| i < 390 ? M::K : M::NOPE } }
class Object; def self.const_missing(s) s == :MADE ? [s, 1] : super end end
t("const_missing") { r = nil; rep { r = MADE; GC.start if rand(50) == 0 }; r }
t("ary") { a = [1, 2, 3]; r = nil; rep { |i| a[1] = i; a[5] = i; r = [a[0], a[-1], a[99], a.first, a[0] + a[1], a.size] }; r }
t("aryidx") { a = (0..9).to_a; rep { |i| a[i % 10] = a[(i + 1) % 10] }; a }
t("hash") { h = {}; rep { |i| h[i % 7] = i; h["s#{i % 3}"] = h[i % 7] }; h }
t("hashdef") { h = Hash.new { |hh, kk| hh[kk] = kk * 2 }; rep { |i| h[i % 9] }; h }
t("stridx") { s = "hello"; r = nil; rep { |i| r = [s[i % 5], s[1, 2], s[0]] }; r }
t("aset") { s = "hello"; rep { |i| s[0] = "J" }; s }
class Idx; def [](i) i * 2 end; def []=(i, v) @v = [i, v] end; def v; @v end; def +(o) [:plus, o] end; def -(o) [:minus, o] end; def *(o) [:mul, o] end; def /(o) [:div, o] end; def <(o) :lt end; def ==(o) :eq end; def !; :not; end end
t("ops") { x = Idx.new; r = nil; rep { |i| x[1] = i; r = [x[4], x[0], x.v, x + 1, x - 2, x * 3, x / 4, x < 1, x == 2, !x, (x + x)[1].equal?(x)] }; r }
t("opassign") { r = nil; rep { x = Idx.new; x += 1; y = Idx.new; y -= 1; r = [x, y] }; r }
t("range") { s = 0; rep(50) { (1..4).each { |i| s += i }; (1...4).each { |i| s += i }; a = 2; s += (a..a + 2).to_a.size }; s }
t("case") { r = []; rep { |i| r[i % 6] = case [1, 2.5, "s", nil, :q, [1]][i % 6] when Integer then :i when Float then :f when String then :s when nil then :n when Symbol then :y else :e end }; r }
t("andor") { r = nil; rep { |i| q = nil; q ||= i; q &&= q + 1; r = [q, (nil || false), (nil && 1), !nil, !1, (not true)] }; r }
t("safe") { r = nil; rep { r = [nil&.foo, b&.x] }; r }
t("masgn") { r = nil; rep { |i| a, (c, d), *e = i, [1, 2], 3, 4; a, c = c, a; r = [a, c, d, e] }; r }
t("sym") { r = nil; rep { r = %w[a b].map(&:upcase) }; r }
t("send") { r = nil; rep { r = [b.send(:sum), b.send(:opt, 1), b.public_send(:sup, 1), b.respond_to?(:zip)] }; r }
t("instance_eval") { r = nil; rep { r = b.instance_eval { @x + 1 } }; r }
t("define_method") { Base.class_eval { define_method(:dm) { |q = 1| @x + q } }; r = nil; rep { r = [b.dm, b.dm(5)] }; r }
t("mm") { c = Class.new { def method_missing(n, *a) [n, a] end; def respond_to_missing?(*) true end }.new; r = nil; rep { r = c.foo(1, 2) }; r }
t("undef") { rep { |i| i < 390 ? b.sum : b.nosuch(1) } =~ /nosuch/ rescue $!.class }
t("redef") { rep { b.sum }; class Base; def sum; "new"; end; end; r = [b.sum, k.sum] rescue "#{$!.class}"; r }
t("redef2") { rep { b.poly(b) }; class Base; def sum; @x + @y; end; end; [b.poly(b), k.sum] }
t("singleton") { c = Base.new(1, 1); rep { c.sum }; def c.sum; :single end; [c.sum, b.sum] }
t("include") { c = Class.new { def foo; 1 end }; d = c.new; rep { d.foo }; m = Module.new { def foo; super + 1 end }; c.send(:prepend, m); rep { d.foo } }
t("alias") { class Base; alias old_sup sup; def sup(a) old_sup(a) + 1000 end; end; rep { b.sup(1) } }
t("redefplus") { r1 = rep { |i| 1 + i }; r1 }
t("fiber") { f = Fiber.new { |a| 400.times { |i| a = Fiber.yield(a + i) }; :done }; s = 0; rep(401) { |i| q = f.resume(i); s += q if q.is_a?(Integer) }; s }
t("enum") { e = [1, 2, 3].each; r = []; rep(3) { r << e.next }; r }
t("catch") { rep { |i| catch(:x) { 10.times { |j| throw :x, j if j == 4 } } } }
t("gc") { a = []; rep(3000) { |i| a[i % 50] = [i.to_s, { i => [i * 1.5] }, "x#{i}"]; }; a[7] }
t("gcclos") { a = []; rep(2000) { |i| v = [i]; a[i % 20] = lambda { v[0] } }; GC.start; a.map(&:call).inject(:+) }
t("many") { def mm9(a, b, c, d, e, f, g, h, i) [a, b, c, d, e, f, g, h, i].inject(:+) end; rep { mm9(1, 2, 3, 4, 5, 6, 7, 8, 9) } }
t("sixteen") { def m16(*a) a.size end; rep { m16(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16) } }
t("locals") { def manyl(q) a = b = c = d = e = f = g = h = i = j = k = l = m = n = o = p = r = s = t = u = v = w = x = y = z = nil; [a, z, q] end; rep { |i| manyl(i) } }
t("uninit") { def ui(q) if q < 0 then zz = 1 end; zz end; rep { |i| [i]; ui(i) } }
t("eval") { r = nil; rep(300) { |i| z = i; r = eval("z + 1") }; r }
t("evaldef") { eval("def evd(a) a * 2 end"); rep { evd(4) } }
t("sort") { a = (1..60).map { |i| i * 37 % 61 }; rep(20) { a.sort { |p, q| q <=> p } }.first(5) }
t("sortby") { a = %w[ccc a bb]; rep { a.sort_by { |q| q.size } } }
t("inject") { rep(30) { (1..50).inject { |a, q| a + q } } }
t("times") { s = 0; 1000.times { |i| s += i }; 1.upto(500) { |i| s += i }; 500.downto(1) { |i| s -= i }; 1.step(100, 7) { |i| s += i }; s }
t("backtrace") { begin; rep { |i| deep(2) if i == 395 }; rescue => e; (e.backtrace || []).size > 3; end }
t("loopstop") { i = 0; loop { i += 1; break i if i > 500 } }
t("while") { i = 0; while true; i += 1; next if i % 2 == 0; break if i > 900; end; i }
t("big") { x = 2**40; r = nil; rep { r = [x + 1, x * x, x == 2**40, x > 5, 5 < x] }; r }
t("marshal") { r = Marshal.load(Marshal.dump([1, "a", 2.5, { a: [nil, true] }])) rescue "none"; r.size }

class S1 < String; def ==(o) :mine end end
t("streq") { a = "abc"; m = S1.new("abc"); z = Object.new; r = nil; rep { r = [a == "abc", a == "x", a != "abc", a != "x", a == nil, a == :abc, nil == a, z == z, z == a, z != z, z != nil, (m == "q"), (m != "q"), 1 != 1.0, 1.5 != 1.5, 2**40 == 2**40, 2**40 != 2**40] }; r }
class C0; def who; 0 end; attr_accessor :v end
$cls = (0...9).map { |i| Class.new(C0) { define_method(:own) { i }; class_eval("def who; #{i} end") if i != 4 } }
t("megamorphic") { o = $cls.map { |c| q = c.new; q.v = 1; q }; s = 0; rep(900) { |i| s = s * 3 % 1000003 + o[i % 9].who; o[i % 5].v += 1; s += o[(i * 7) % 9].v }; s }
t("megaredef") { o = $cls.map(&:new); r = []; rep(40) { |i| $cls[i % 9].class_eval("def who; #{i * 10} end"); r << o.map(&:who).inject(:+) }; r.last(3) }
t("capture") { def cap(a) b = a * 2; l = lambda { b += 1; b }; l.call; return l end; r = nil; rep { |i| q = cap(i); w = cap(i + 1); r = [q.call, w.call, q.call] }; r }
t("capblk") { def cb(&b) [1, 2].each { |v| b.call(v) }; b end; x = 0; rep { cb { |v| x += v } }; x }
t("corelib") { r = nil; rep { |i| r = [5.between?(1, i), (-i).abs, -(i + 0.5), i.clamp(3, 9), [3, 1, 2].sort, [1, 1, 2].uniq] }; r }
t("thrash") { h = []; rep(300) { |i| c = Class.new { def q; 5 end }; h[i % 10] = c.new.q }; h.uniq }
t("bigneg") { r = []; a = -4294967290; rep(30) { |i| a += -i; r << a }; [r[0], r[5], r[29], -2**31 + -2**31 + -2**31, -(2**32) + -2147483648, 2**40 - -2147483648, -(2**40) - 2147483647] }
puts "T end"
