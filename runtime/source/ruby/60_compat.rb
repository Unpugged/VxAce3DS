# Game compatibility (loaded after the RGSS prelude, so its definitions win). Stubs warn once, then do nothing.
module Kernel
  def rgss_main
    VxProf.install if VxProf::ON
    __vxace_stock
    begin
      yield
    rescue RGSSReset
      retry
    end
  end
  def rgss_stop; loop { Graphics.update }; end
  # Slow scripts are logged by name. GC must stay on here: games like LonaRPG load their main
  # loop (rgss_main) through load_script, so a script may never return.
  def load_script(file)
    t = Graphics.__ms
    begin
      eval(File.read(file), TOPLEVEL_BINDING, file)
    ensure
      dt = Graphics.__ms - t
      print sprintf("slow script %s: %.0f ms\n", file, dt) if dt > 1000
    end
  end
  def require(name); __vxace_warn_once("require #{name}"); false; end
  def require_relative(name); require(name); end
end
TOPLEVEL_BINDING = binding unless defined?(TOPLEVEL_BINDING)

# Profiler (temporary): wraps every method with "update" or "refresh" in its name on classes the
# game defines or reopens, and every 5 s logs the methods that took the most time (inclusive).
module VxProf
  ON = false
  BASE = Object.constants
  EXTRA = [:Sprite, :Window, :Plane, :Viewport, :Tilemap, :Bitmap]
  @t = {}
  @n = {}
  @last = nil
  @frames = 0
  def self.add(key, dt)
    @t[key] = (@t[key] || 0.0) + dt
    @n[key] = (@n[key] || 0) + 1
  end
  def self.wrap(k, m)
    orig = :"__vxp_#{k.name}_#{m}"
    return if k.method_defined?(orig) || k.private_method_defined?(orig)
    priv = k.private_instance_methods(false).include?(m)
    key = "#{k}##{m}"
    k.send(:alias_method, orig, m)
    k.send(:define_method, m) do |*a, &b|
      t0 = Graphics.__ms
      begin
        __send__(orig, *a, &b)
      ensure
        VxProf.add(key, Graphics.__ms - t0)
      end
    end
    k.send(:private, m) if priv
  end
  def self.install
    count = 0
    ((Object.constants - BASE) + EXTRA).uniq.each do |c|
      k = Object.const_get(c) rescue next
      next unless k.is_a?(Module)
      (k.instance_methods(false) + k.private_instance_methods(false)).uniq.each do |m|
        s = m.to_s
        next unless s.include?("update") || s.include?("refresh")
        next if s.start_with?("__vxp_")
        begin
          wrap(k, m)
          count += 1
        rescue Exception => e
          print "VxProf: can't wrap #{k}##{m}: #{e.message}
"
        end
      end
    end
    print "VxProf: wrapped #{count} methods
"
    class << Graphics
      alias_method :__vxp_gupdate, :update
      def update
        VxProf.tick
        __vxp_gupdate
      end
    end
  end
  def self.tick
    @frames += 1
    now = Graphics.__ms
    @last ||= now
    return if now - @last < 5000.0
    span = now - @last
    top = @t.keys.sort_by { |k| -@t[k] }.first(18)
    print sprintf("VxProf: %d frames in %.0f ms
", @frames, span)
    top.each { |k| print sprintf("  %8.1f ms %6d calls  %s
", @t[k], @n[k], k) }
    @t.clear
    @n.clear
    @frames = 0
    @last = Graphics.__ms
  end
end
class RGSSReset < Exception; end unless defined?(RGSSReset)

# DL (Ruby 1.9's C-pointer library), as keyboard scripts use it: DL.malloc hands out a fake
# address backed by a Ruby String, and CPtr reads and writes its bytes.
module DL
  @heap = {}
  @next = 0x10000
  def self.malloc(n)
    a = @next
    @next += (n + 16) & ~15
    @heap[a] = 0.chr * n
    a
  end
  def self.free(a) = @heap.delete(a)
  def self.__buf(a) = @heap[a]
  def self.__set(a, s) = (@heap[a] = s)

  class CPtr
    attr_reader :size
    def initialize(addr, size = 0, *_)
      if addr.is_a?(String)
        @addr = DL.malloc(addr.size)
        DL.__buf(@addr).replace(addr)
        size = addr.size
      else
        @addr = addr.to_i
        DL.__set(@addr, 0.chr * size) unless DL.__buf(@addr)
      end
      @size = size
    end
    def self.malloc(n, *_) = new(DL.malloc(n), n)
    def self.[](v) = new(v)
    def to_i = @addr
    def ptr = self
    def free = DL.free(@addr)
    def [](i, len = nil)
      b = DL.__buf(@addr)
      len ? b[i, len] : (b.getbyte(i) || 0)
    end
    def []=(i, *rest)
      b = DL.__buf(@addr)
      if rest.size == 2
        b[i, rest[0]] = rest[1].to_s
      else
        b.setbyte(i, rest[0].to_i & 0xff)
      end
    end
    def to_s(len = nil)
      b = DL.__buf(@addr)
      len ? b[0, len] : b.split(0.chr, 2)[0].to_s
    end
    def to_str(len = nil) = len ? to_s(len) : DL.__buf(@addr).dup
  end
end

# Win32API: no Windows here. Emulate the window/screen queries games use to size
# themselves (as if on a 1920x1080 desktop); everything else warns once and returns 0.
class Win32API
  SCREEN_W = 1920
  SCREEN_H = 1080
  HANDLE = 0x1000
  # How `call` answers: 0 nothing to do, 1 __call_known, 2 and up in C. Keep in step with w32_call.
  KINDS = { 'GetAsyncKeyState' => 2, 'GetKeyState' => 2, 'GetKeyboardState' => 3,
            'XInputGetState' => 4, 'XInputSetState' => 5 }
  def initialize(dll, func, *_)
    @dll = dll.to_s.downcase.sub(/\.dll\z/, '')
    @func = func.to_s.sub(/[AW]\z/, '')
    @kind = KINDS[@func]
    @kind ||= %w[GetSystemMetrics SystemParametersInfo GetWindowRect GetClientRect FindWindow
                GetDC CreateWindowEx GetActiveWindow GetForegroundWindow
                ShowWindow UpdateWindow SetWindowPos SetWindowLong FillRect ReleaseDC
                CreateSolidBrush DeleteObject SendInput GetPrivateProfileString
                WritePrivateProfileString SetKeyboardState GetKeyboardLayout
                MapVirtualKeyEx MapVirtualKey ToUnicodeEx ToUnicode ToAscii ShowCursor
                ScreenToClient GetCursorPos].include?(@func) ? 1 : 0
    __vxace_warn_once("Win32API #{dll}.#{func}") if @kind == 0
  end

  # The functions that `call` (w32_call in source/rgss/ruby.c) doesn't answer itself.
  def __call_known(*a)
    case @func
    when 'GetSystemMetrics'
      case a[0] when 0, 16 then SCREEN_W when 1, 17 then SCREEN_H else 0 end
    when 'SystemParametersInfo'
      __fill(a[2], [0, 0, SCREEN_W, SCREEN_H - 40]) if a[0] == 0x30
      1
    when 'GetWindowRect'
      __fill(a[1], [0, 0, Graphics.width, Graphics.height]); 1
    when 'GetClientRect'
      __fill(a[1], [0, 0, Graphics.width, Graphics.height]); 1
    when 'FindWindow', 'GetDC', 'CreateWindowEx', 'GetActiveWindow', 'GetForegroundWindow',
         'CreateSolidBrush'
      HANDLE
    when 'ShowWindow', 'UpdateWindow', 'SetWindowPos', 'FillRect', 'ReleaseDC', 'DeleteObject'
      1
    when 'GetKeyboardState'
      # (buf): 256 bytes, 0x80 per held key. Called once a frame by keyboard scripts, with a String or
      # an address. Which 3DS button is which key: source/controls.c.
      buf = a[0].is_a?(String) ? a[0] : DL.__buf(a[0].to_i)
      Input.__keyboard_state(buf, true) if buf
      1
    when 'GetAsyncKeyState', 'GetKeyState'
      Input.__vk_down?(a[0].to_i) ? -32640 : 0  # 0x8080 as a signed SHORT: passes &0x8000, &0x80 and <0 checks
    when 'SetKeyboardState', 'ShowCursor'
      1
    when 'GetKeyboardLayout'
      0x04090409
    when 'GetPrivateProfileString'
      # (section, key, default, buf, size, file): hand back the default.
      d = a[2].to_s
      a[3].replace(d + 0.chr * [a[3].size - d.size, 0].max) if a[3].is_a?(String)
      d.size
    else
      0
    end
  end

  private

  def __fill(buf, longs)
    buf.replace(longs.pack('l*')) if buf.is_a?(String)
  end
end

# Ruby's sleep: keep the screen alive while waiting.
module Kernel
  def sleep(t = nil)
    frames = t ? (t * Graphics.frame_rate).round : 1 << 30
    frames.times { Graphics.update }
    t ? t.round : 0
  end

  # Kernel#open for files (no pipes on 3DS).
  def open(path, *args, &blk)
    File.open(path, *args, &blk)
  end
end

# Dir.glob with {a,b} braces and wildcards / ** in folder names, built on the C
# single-folder glob.
class << Dir
  alias __glob_leaf glob

  def glob(pats, flags = 0, &blk)
    res = []
    Array(pats).each do |p|
      __expand_braces(p.to_s).each { |q| res.concat(__glob_path(q)) }
    end
    res.uniq!
    return res unless blk
    res.each(&blk)
    nil
  end

  def [](*pats)
    glob(pats.flatten)
  end

  def __expand_braces(p)
    i = p.index("{")
    return [p] unless i
    depth = 0
    j = i
    while j < p.size
      depth += 1 if p[j] == "{"
      depth -= 1 if p[j] == "}"
      break if depth == 0
      j += 1
    end
    return [p] if j >= p.size
    alts, cur, depth = [], "", 0
    p[i + 1...j].each_char do |c|
      if c == "," && depth == 0
        alts << cur
        cur = ""
      else
        depth += 1 if c == "{"
        depth -= 1 if c == "}"
        cur << c
      end
    end
    alts << cur
    alts.flat_map { |a| __expand_braces(p[0...i] + a + p[j + 1..-1]) }
  end

  def __wild?(s)
    s.include?("*") || s.include?("?") || s.include?("[")
  end

  def __subdirs(base)
    __glob_leaf("#{base}*").select { |d| File.directory?(d) }.map { |d| d + "/" }
  end

  def __glob_path(p)
    parts = p.split("/", -1)
    last = parts.pop
    return __glob_leaf(p) unless parts.any? { |c| __wild?(c) }
    bases = [""]
    parts.each do |c|
      if c == "**"
        all, todo = [], bases.dup
        until todo.empty?
          b = todo.shift
          all << b
          todo.concat(__subdirs(b))
        end
        bases = all
      elsif __wild?(c)
        bases = bases.flat_map do |b|
          __glob_leaf("#{b}#{c}").select { |d| File.directory?(d) }.map { |d| d + "/" }
        end
      else
        bases = bases.map { |b| "#{b}#{c}/" }
      end
    end
    bases.flat_map { |b| __glob_leaf("#{b}#{last}") }
  end
end

# game_guy's pure-Ruby JSON decoder (shipped by LonaRPG and others) is quadratic on mruby, where
# indexing a UTF-8 string by character is linear. As soon as a script defines it, swap in the
# native parser in source/rgss/json.c, which reproduces its quirks. A later redefinition wins.
class Module
  def singleton_method_added(name)
    return unless name == :decode && !@__vx_native_json
    return unless self.name == 'JSON' && const_defined?(:TOKEN_WHITESPACE)
    @__vx_native_json = true
    singleton_class.send(:define_method, :decode) { |json| VxAce3DS.json_decode(json) }
    __vxace_warn_once("JSON.decode: using the native parser")
  end
end

# The widely shared Bitmap export script ("Bitmap Export" by Zeus81, and its copies) reads and writes a
# bitmap's pixels at its address in RGSS's memory, through RtlMoveMemory. Games use it to put a screenshot
# in each save. When a script defines those methods, put ours in their place. A later redefinition wins.
class Bitmap
  def __vx_get_data
    __bytes(0)
  end

  def __vx_set_data(data)
    __set_bytes(data)
  end

  def __vx_get_data_ptr
    data = __bytes(0)
    def data.free; end
    return data unless block_given?
    yield data
  end

  def __vx_export_png(filename)
    chunk = lambda { |s| [s.bytesize - 4].pack("N") + s + [Zlib.crc32(s)].pack("N") }
    File.open(filename, "wb") do |f|
      f.write("\x89PNG\r\n\x1a\n")
      f.write(chunk.call("IHDR" + [width, height, 8, 6, 0, 0, 0].pack("N2C5")))
      f.write(chunk.call("IDAT" + Zlib::Deflate.deflate(__bytes(1))))
      f.write(chunk.call("IEND"))
    end
  end

  def self.method_added(name)
    super
    return unless name == :get_data || name == :set_data || name == :get_data_ptr || name == :export_png
    @__vx_swapped ||= {}
    return if @__vx_swapped[name] || !method_defined?(:last_row_address)
    @__vx_swapped[name] = true
    alias_method name, :"__vx_#{name}"
  end
end

# LonaRPG's FileGetter.read_EventLib checks each library event for a duplicate name by walking
# every event seen so far: about 800,000 block calls for its 1,262 events, minutes on the 3DS.
# Same result and the same errors, with a hash lookup instead.
class Module
  alias_method :__vx_sma_json, :singleton_method_added
  def singleton_method_added(name)
    __vx_sma_json(name)
    return unless name == :read_EventLib && !@__vx_fast_eventlib && self.name == 'FileGetter'
    @__vx_fast_eventlib = true
    singleton_class.send(:define_method, :read_EventLib) do
      return load_data("Data/MonsterLib.rvdata2") if FileGetter::COMPRESSED
      mapinfo = load_data("Data/MapInfos.rvdata2")
      lib_map = /(-lib-)(.+)/
      library = {}
      existing_ev = {}
      mapinfo.keys.each do |mapkey|
        next if !lib_map.match(mapinfo[mapkey].name)
        librarymap = load_data(sprintf("Data/Map%03d.rvdata2", mapkey))
        librarymap.events.each_key do |evkey|
          lib_ev = librarymap.events[evkey]
          event_name = lib_ev.name
          raise "no event name given on event id=#{lib_ev.id}" if event_name.to_s.empty?
          if (evl = existing_ev[event_name])
            raise "dup ev=#{event_name} at (#{evl[0]},x=>#{evl[1]},y=>#{evl[2]})|(#{mapinfo[mapkey].name},x=>#{lib_ev.x},y=>#{lib_ev.y})"
          end
          existing_ev[event_name] = [mapinfo[mapkey].name, lib_ev.x, lib_ev.y]
          library[event_name] = [mapinfo[mapkey].name, lib_ev]
        end
      end
      save_data(library, "Data/MonsterLib.rvdata2") if FileGetter::WRITING_LIST
      library
    end
    __vxace_warn_once("FileGetter.read_EventLib: using the hash-based duplicate check")
  end
end

# The "Full Input Module" keyboard script many games ship (LonaRPG's HIME_AllKey is one) updates
# 256 keys in a Ruby loop every frame. Same result from C (source/rgss/keyscript.c), used only if the
# game's method compiles to the same code as this copy of it.
module VxAce3DS
  module KnownScripts
    def self.full_input_update
      GetKeyboardState.call(@state.to_i)
      0.upto(255) do |key|
        if @state[key] & DOWN_STATE_MASK == DOWN_STATE_MASK
          @released[key] = false
          @pressed[key]  = true if (@triggered[key] = !@pressed[key])
          @repeated[key] < 17 ? @repeated[key] += 1 : @repeated[key] = 15
        elsif !@released[key] and @pressed[key]
          @triggered[key] = false
          @pressed[key]   = false
          @repeated[key]  = 0
          @released[key]  = true
        else
          @released[key]  = false
        end
      end
    end
  end
end

class Module
  alias_method :__vx_sma_eventlib, :singleton_method_added
  def singleton_method_added(name)
    __vx_sma_eventlib(name)
    return unless name == :update && !@__vx_fast_keys && self.name == 'Input'
    return unless VxAce3DS.__same_code(self, :update, VxAce3DS::KnownScripts, :full_input_update)
    @__vx_fast_keys = true
    singleton_class.send(:alias_method, :__vx_update_ruby, :update)
    singleton_class.send(:define_method, :update) do
      next __vx_update_ruby unless Input::DOWN_STATE_MASK == 0x80 && @state.is_a?(DL::CPtr)
      addr = @state.to_i
      Input::GetKeyboardState.call(addr)
      next 0 if VxAce3DS.__key_edges(DL.__buf(addr), @triggered, @pressed, @released, @repeated)
      __vx_update_ruby
    end
    __vxace_warn_once("Input.update: using the native key loop")
  end
end
