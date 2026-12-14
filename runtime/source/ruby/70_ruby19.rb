# What RGSS3's Ruby (1.9.2) has and mruby doesn't. The list comes from asking RGSS301.dll itself for every
# class, method and constant (reference/README.md). Left out on purpose: process control, sockets, file
# ownership, Complex numbers, encodings other than UTF-8.

# ---------------------------------------------------------------- constants, errors

TRUE = true unless defined?(TRUE)
FALSE = false unless defined?(FALSE)
NIL = nil unless defined?(NIL)
ARGV = [] unless defined?(ARGV)
RGSS_VERSION = '3.0.1'
RUBY_PLATFORM = 'i386-mswin32_90' unless defined?(RUBY_PLATFORM)
RUBY_PATCHLEVEL = 0 unless defined?(RUBY_PATCHLEVEL)
RUBY_RELEASE_DATE = '2010-08-18' unless defined?(RUBY_RELEASE_DATE)

# The Windows user. Programs put settings in these folders, so here they're inside the save folder.
ENV = { 'USERNAME' => 'Player', 'COMPUTERNAME' => '3DS', 'OS' => 'Windows_NT', 'USERPROFILE' => 'UserProfile',
        'APPDATA' => 'UserProfile/AppData', 'LOCALAPPDATA' => 'UserProfile/LocalAppData',
        'TEMP' => 'UserProfile/Temp', 'TMP' => 'UserProfile/Temp' } unless defined?(ENV)

class LoadError < ScriptError; end unless defined?(LoadError)
class SecurityError < Exception; end unless defined?(SecurityError)
class SignalException < Exception; end unless defined?(SignalException)
class Interrupt < SignalException; end unless defined?(Interrupt)
class EncodingError < StandardError; end unless defined?(EncodingError)
class ThreadError < StandardError; end unless defined?(ThreadError)
module Encoding
  class CompatibilityError < EncodingError; end
  class ConverterNotFoundError < EncodingError; end
  class InvalidByteSequenceError < EncodingError; end
  class UndefinedConversionError < EncodingError; end
end
# mruby has one Integer class. Small numbers are Fixnums; nothing is ever a Bignum.
class Bignum < Integer; end unless defined?(Bignum)

class SystemExit
  def success?; status == 0; end unless method_defined?(:success?)
end

# ---------------------------------------------------------------- Object, Module

module Kernel
  alias_method :__id__, :object_id unless method_defined?(:__id__)
  def public_method(name) = method(name) unless method_defined?(:public_method)
  def printf(fmt = nil, *args)
    return nil if fmt.nil?
    fmt.respond_to?(:write) ? fmt.write(format(*args)) : print(format(fmt, *args))
    nil
  end
  def putc(c) = (print(c.is_a?(Integer) ? (c & 255).chr : c.to_s[0]); c)
  def load(file, _wrap = false)
    path = [file, 'Data/' + file, 'Data/Scripts/' + file].find { |f| File.file?(f) }
    raise LoadError, "no such file to load -- #{file}" unless path
    eval(File.read(path), TOPLEVEL_BINDING, file)
    true
  end
  def at_exit(&block) = (($__vx_at_exit ||= []) << block; block)
  def abort(msg = nil) = (puts(msg) if msg; exit(1))
  # There are no other programs to start, and no signals or keyboard input.
  def system(*cmd) = (__vxace_warn_once("system #{cmd.first}"); nil)
  def exec(*cmd) = system(*cmd)
  def spawn(*cmd) = system(*cmd)
  def `(cmd) = (system(cmd); '')
  def gets(*) = nil
  def trap(*) = nil
  def autoload(*) = nil
  def autoload?(*) = nil
  def set_trace_func(*) = nil
  def trace_var(*) = nil
  def untrace_var(*) = nil
  private :printf, :putc, :load, :at_exit, :abort, :system, :exec, :spawn, :`, :gets, :trap, :autoload,
          :autoload?, :set_trace_func, :trace_var, :untrace_var
end

class Module
  unless method_defined?(:public_method_defined?)
    def public_method_defined?(name)
      method_defined?(name) && !private_method_defined?(name) && !protected_method_defined?(name)
    end
  end
  unless method_defined?(:protected_method_defined?)
    def protected_method_defined?(name) = protected_instance_methods.include?(name.to_sym)
  end
  def public_instance_method(name) = instance_method(name) unless method_defined?(:public_instance_method)
end

# $stdout and friends: the log.
class VxAceConsole < IO
  def initialize(n) = @n = n
  def write(*a) = (s = a.join; __vxace_write(s); s.bytesize)
  def fileno = @n
  def flush = self
  def sync = true
  def sync=(v); v; end
  def tty? = false
  alias isatty tty?
  def close = nil
  def closed? = false
  def gets(*) = nil
  def read(*) = ''
  def printf(*a) = (write(format(*a)); nil)
  def putc(c) = (write(c.is_a?(Integer) ? (c & 255).chr : c.to_s[0]); c)
  def reopen(*) = self
  def inspect = "#<IO:#{%w[<STDIN> <STDOUT> <STDERR>][@n]}>"
end
STDIN = VxAceConsole.new(0) unless defined?(STDIN)
STDOUT = VxAceConsole.new(1) unless defined?(STDOUT)
STDERR = VxAceConsole.new(2) unless defined?(STDERR)
$stdin ||= STDIN
$stdout ||= STDOUT
$stderr ||= STDERR

# ---------------------------------------------------------------- numbers, ranges

class Numeric
  def real; self; end unless method_defined?(:real)
  def real?; true; end unless method_defined?(:real?)
  def imaginary; 0; end unless method_defined?(:imaginary)
  def conj; self; end unless method_defined?(:conj)
  def abs2; self * self; end unless method_defined?(:abs2)
  def arg; self < 0 ? Math::PI : 0; end unless method_defined?(:arg)
  alias imag imaginary unless method_defined?(:imag)
  alias conjugate conj unless method_defined?(:conjugate)
  alias angle arg unless method_defined?(:angle)
  alias phase arg unless method_defined?(:phase)
end

class Float
  def to_int; to_i; end unless method_defined?(:to_int)
  def magnitude; abs; end unless method_defined?(:magnitude)
  ROUNDS = 1 unless const_defined?(:ROUNDS)
end

class Integer
  def gcdlcm(n) = [gcd(n), lcm(n)] unless method_defined?(:gcdlcm)
  def rationalize(_eps = nil) = to_r unless method_defined?(:rationalize)
end

class Range
  unless method_defined?(:step)
    def step(n = 1)
      return to_enum(:step, n) unless block_given?
      raise ArgumentError, "step can't be negative" if n < 0
      raise ArgumentError, "step can't be 0" if n == 0
      a = self.begin
      e = self.end
      if a.is_a?(Float) || e.is_a?(Float) || n.is_a?(Float)
        count = ((e - a) / n.to_f + 1e-9).floor
        (0..count).each do |i|
          v = a + i * n.to_f
          yield v unless exclude_end? && v >= e
        end
      elsif a.is_a?(Numeric)
        while exclude_end? ? a < e : a <= e
          yield a
          a += n
        end
      else
        each_with_index { |v, i| yield v if i % n == 0 }
      end
      self
    end
  end
end

class Random
  alias_method :__vx_rand, :rand
  def rand(max = 0)
    max.is_a?(Float) && max > 0 ? __vx_rand * max : __vx_rand(max)
  end
  def self.new_seed = rand(0x7fffffff) unless respond_to?(:new_seed)
end

# ---------------------------------------------------------------- strings, symbols, collections

class String
  def sum(bits = 16)
    n = bytes.inject(0) { |a, b| a + b }
    bits > 0 ? n & ((1 << bits) - 1) : n
  end unless method_defined?(:sum)
  def self.try_convert(o) = o.respond_to?(:to_str) ? o.to_str : nil
end

class Symbol
  alias id2name to_s unless method_defined?(:id2name)
  def succ; to_s.succ.to_sym; end unless method_defined?(:succ)
  alias next succ unless method_defined?(:next)
  def swapcase; to_s.swapcase.to_sym; end unless method_defined?(:swapcase)
  def encoding; to_s.encoding; end unless method_defined?(:encoding)
end

class Array
  def to_ary; self; end unless method_defined?(:to_ary)
  def self.try_convert(o) = o.respond_to?(:to_ary) ? o.to_ary : nil
end

class Hash
  # Ruby 1.9 writes {:a=>1}; mruby writes Ruby 3.4's {a: 1}.
  def inspect
    return '{}' if empty?
    return '{...}' if @__inspecting
    @__inspecting = true
    begin
      '{' + map { |k, v| k.inspect + '=>' + v.inspect }.join(', ') + '}'
    ensure
      remove_instance_variable(:@__inspecting)
    end
  end
  alias to_s inspect

  def index(value) = key(value) unless method_defined?(:index)
  def self.try_convert(o) = o.respond_to?(:to_hash) ? o.to_hash : nil
end

class Regexp
  def self.try_convert(o) = o.is_a?(Regexp) ? o : nil
end

class Struct
  alias_method :__vx_each, :each
  alias_method :__vx_each_pair, :each_pair
  def each(&block) = block ? __vx_each(&block) : to_enum(:each)
  def each_pair(&block) = block ? __vx_each_pair(&block) : members.zip(to_a).each
end

module Enumerable
  unless method_defined?(:slice_before)
    def slice_before(pattern = nil, &block)
      res = []
      each do |v|
        cut = block ? block.call(v) : pattern === v
        res.empty? || cut ? res << [v] : res.last << v
      end
      res.each
    end
  end
end

# RGSS's Rect can be saved, like Color, Tone and Table (which are in C).
class Rect
  def _dump(_limit = -1) = [x, y, width, height].pack('l<4') unless method_defined?(:_dump)
  def self._load(data) = new(*data.unpack('l<4')) unless respond_to?(:_load)
end

class Tone
  def to_s = format('(%f, %f, %f, %f)', red, green, blue, gray)
  alias inspect to_s
end

$/ ||= "\n"

class Time
  def tv_sec; to_i; end unless method_defined?(:tv_sec)
  def tv_usec; usec; end unless method_defined?(:tv_usec)
  def subsec; Rational(usec, 1000000); end unless method_defined?(:subsec)
  def isdst; dst?; end unless method_defined?(:isdst)
  def succ; self + 1; end unless method_defined?(:succ)
  def to_a; [sec, min, hour, day, month, year, wday, yday, dst?, zone]; end unless method_defined?(:to_a)
  def round(digits = 0)
    us = usec
    unit = 10**(6 - digits)
    digits >= 6 ? self : Time.at(to_i, (us + unit / 2) / unit * unit)
  end unless method_defined?(:round)
end

module GC
  def self.count; 0; end unless respond_to?(:count)
  def self.stress; false; end unless respond_to?(:stress)
  def self.stress=(v); v; end unless respond_to?(:stress=)
  def garbage_collect; GC.start; end unless method_defined?(:garbage_collect)
end

module ObjectSpace
  class << self
    alias_method :__vx_each_object, :each_object
    def each_object(*args, &block)
      return __vx_each_object(*args, &block) if block
      list = []
      __vx_each_object(*args) { |o| list << o }
      list.each
    end
  end
  def self.garbage_collect(*) = GC.start unless respond_to?(:garbage_collect)
  def self.define_finalizer(_obj, block = nil) = [0, block] unless respond_to?(:define_finalizer)
  def self.undefine_finalizer(obj) = obj unless respond_to?(:undefine_finalizer)
end

module Process
  CLOCK_REALTIME = 0
  CLOCK_MONOTONIC = 1
  Tms = Struct.new(:utime, :stime, :cutime, :cstime)
  def self.pid = 1
  def self.ppid = 0
  def self.times = Tms.new(Graphics.__ms / 1000.0, 0.0, 0.0, 0.0)
  def self.clock_gettime(*) = Graphics.__ms / 1000.0
  def self.exit(status = true) = Kernel.exit(status)
end unless defined?(Process)

# ---------------------------------------------------------------- files

class IO
  SEEK_SET = 0
  SEEK_CUR = 1
  SEEK_END = 2
  def to_io = self
  def sync = true
  def sync=(v); v; end
  def fsync = 0
  def fileno = 3
  def tty? = false
  alias isatty tty?
  def printf(*a) = (write(format(*a)); nil)
  def putc(c) = (write(c.is_a?(Integer) ? (c & 255).chr : c.to_s[0]); c)
  def getbyte = (s = __c_read(1); s && !s.empty? ? s.getbyte(0) : nil)
  def readbyte = getbyte || raise(EOFError, 'end of file reached')
  def getc
    b = __c_read(1)
    return nil if b.nil? || b.empty?
    c = b.getbyte(0)
    more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0
    b << __c_read(more) if more > 0
    b.force_encoding('UTF-8')
  end
  def readchar = getc || raise(EOFError, 'end of file reached')
  def readline(*a) = gets(*a) || raise(EOFError, 'end of file reached')
  def each_byte = (while (b = getbyte); yield b; end; self)
  def each_char = (while (c = getc); yield c; end; self)
  def bytes = (a = []; each_byte { |b| a << b }; a.each)
  def chars = (a = []; each_char { |c| a << c }; a.each)
  def lines(*) = readlines.each
  def each(*a, &b) = each_line(*a, &b)
  def sysread(*a) = read(*a)
  def syswrite(s) = write(s)
  def readpartial(*a) = read(*a)
  def set_encoding(*) = self
  def external_encoding = Encoding::UTF_8
  def internal_encoding = nil
  def self.read(path, *_) = File.read(path)
  def self.readlines(path, *_) = File.readlines(path)
  def self.binread(path, *_) = File.binread(path)
  def self.foreach(path, *_, &b) = File.foreach(path, &b)
end

class File
  Separator = '/'
  module Constants
    RDONLY = 0; WRONLY = 1; RDWR = 2; APPEND = 8; CREAT = 256; EXCL = 1024; NONBLOCK = 1; TRUNC = 512; BINARY = 32768
    LOCK_SH = 1; LOCK_EX = 2; LOCK_NB = 4; LOCK_UN = 8
    FNM_NOESCAPE = 1; FNM_PATHNAME = 2; FNM_DOTMATCH = 4; FNM_CASEFOLD = 8; FNM_SYSCASE = 8
  end
  Constants.constants.each { |c| const_set(c, Constants.const_get(c)) unless const_defined?(c) }

  # Files have one date here, and every file can be read and written.
  class Stat
    attr_reader :size, :mtime
    def initialize(path)
      raise Errno::ENOENT, "No such file or directory - #{path}" unless File.exist?(path)
      @dir = File.directory?(path)
      @size = @dir ? 0 : File.size(path)
      @mtime = File.mtime(path)
    end
    alias atime mtime
    alias ctime mtime
    def file? = !@dir
    def directory? = @dir
    def size? = @size > 0 ? @size : nil
    def zero? = @size == 0
    def readable? = true
    def writable? = true
    def executable? = false
    def symlink? = false
    def mode = 0100644
    def ftype = @dir ? 'directory' : 'file'
    def <=>(other) = mtime <=> other.mtime
  end

  class << self
    def atime(path) = mtime(path)
    def ctime(path) = mtime(path)
    def stat(path) = Stat.new(path)
    def lstat(path) = Stat.new(path)
    def ftype(path) = stat(path).ftype
    def path(path) = path.to_s
    def split(path) = [dirname(path), basename(path)]
    def size?(path) = file?(path) && (s = size(path)) > 0 ? s : nil
    def zero?(path) = file?(path) && size(path) == 0
    def readable?(path) = exist?(path)
    def readable_real?(path) = exist?(path)
    def writable?(path) = exist?(path)
    def writable_real?(path) = exist?(path)
    def executable?(path) = exist?(path) && %w[.exe .bat .com .cmd].include?(extname(path).downcase)
    def executable_real?(path) = executable?(path)
    def owned?(path) = exist?(path)
    def symlink?(_path) = false
    def socket?(_path) = false
    def pipe?(_path) = false
    def identical?(a, b) = exist?(a) && expand_path(a).downcase == expand_path(b).downcase
    def realpath(path, *_) = expand_path(path)
    def realdirpath(path, *_) = expand_path(path)
    def utime(_atime, _mtime, *paths) = paths.size
    def chmod(_mode, *paths) = paths.size
    def umask(*) = 0
    def truncate(path, size) = (data = binread(path); binwrite(path, data.byteslice(0, size).ljust(size, "\0")); 0)

    def fnmatch(pattern, path, flags = 0)
      re = ''
      chars = pattern.chars.to_a
      i = 0
      while i < chars.size
        c = chars[i]
        case c
        when '*' then re << (flags & FNM_PATHNAME != 0 ? '[^/]*' : '.*')
        when '?' then re << (flags & FNM_PATHNAME != 0 ? '[^/]' : '.')
        when '[', ']', '-' then re << (c == '[' && chars[i + 1] == '!' ? (i += 1; '[^') : c)
        when "\\" then re << Regexp.escape(chars[i += 1].to_s)
        else re << Regexp.escape(c)
        end
        i += 1
      end
      return false if path.start_with?('.') && !pattern.start_with?('.') && flags & FNM_DOTMATCH == 0
      !!Regexp.new("\\A#{re}\\z", flags & FNM_CASEFOLD != 0).match(path)
    end
    alias fnmatch? fnmatch
  end

  def to_path = path
  def mtime = File.mtime(path)
  def atime = mtime
  def ctime = mtime
  def stat = File::Stat.new(path)
  def flock(_op) = 0
  def chmod(_mode) = 0
  def close_write = nil
  def close_read = nil
end

module FileTest
  %w[readable? writable? executable? symlink? socket? pipe? owned? identical? readable_real? writable_real?
     executable_real?].each do |name|
    define_singleton_method(name) { |*a| File.__send__(name, *a) } unless respond_to?(name)
  end
end

class Dir
  include Enumerable
  attr_reader :path
  alias to_path path

  def initialize(path)
    raise Errno::ENOENT, "No such file or directory - #{path}" unless File.directory?(path)
    @path = path.to_s
    @list = Dir.entries(path)
    @pos = 0
  end

  def each = (while (f = read); yield f; end; self)
  def read = (f = @list[@pos]; @pos += 1 if f; f)
  def pos = @pos
  def pos=(n); @pos = n; end
  def seek(n) = (@pos = n; self)
  alias tell pos
  def rewind = seek(0)
  def close = nil

  def self.open(path)
    d = new(path)
    block_given? ? yield(d) : d
  end
  def self.foreach(path, &block) = entries(path).each(&block) && nil
  def self.home(*) = ENV['USERPROFILE']
  def self.rmdir(path) = (File.delete(path); 0)
  def self.delete(path) = rmdir(path)
  def self.unlink(path) = rmdir(path)
end

# ---------------------------------------------------------------- Zlib streams

module Zlib
  NO_COMPRESSION = 0
  BEST_SPEED = 1
  BEST_COMPRESSION = 9
  DEFAULT_COMPRESSION = -1
  DEFAULT_STRATEGY = 0
  FILTERED = 1
  HUFFMAN_ONLY = 2
  MAX_WBITS = 15
  DEF_MEM_LEVEL = 8
  MAX_MEM_LEVEL = 9
  NO_FLUSH = 0
  SYNC_FLUSH = 2
  FULL_FLUSH = 3
  FINISH = 4
  ZLIB_VERSION = '1.2.3'
  %w[MemError NeedDict StreamEnd StreamError VersionError].each { |n| const_set(n, Class.new(Error)) unless const_defined?(n) }
  def self.zlib_version = ZLIB_VERSION

  # The streaming classes collect their input and do the work in one go at the end.
  module Stream
    def finished? = @finished
    def close = nil
    def closed? = false
    def reset = (@in = ''; @finished = false; nil)
    def total_in = @in.bytesize
    alias ended? closed?
    alias end close
    alias stream_end? finished?
  end

  class Deflate
    include Stream
    def initialize(level = nil, *_) = (@level = level; reset)
    def <<(s) = (@in << s; self)
    def deflate(s, flush = NO_FLUSH) = (@in << s.to_s; flush == FINISH ? finish : '')
    def flush(*) = ''
    def params(*) = nil
    def finish = (return '' if @finished; @finished = true; Deflate.deflate(@in))
  end

  class Inflate
    include Stream
    def initialize(*_) = reset
    def <<(s) = (@in << s; self)
    def inflate(s)
      @in << s if s
      out = Inflate.inflate(@in)
      @finished = true
      out
    rescue Zlib::Error
      raise if s.nil?
      ''
    end
    def finish = ''
    def sync(*) = false
    def sync_point? = false
  end
end

# ---------------------------------------------------------------- threads

# A thread is a Fiber that gets a turn on every Graphics.update, until it sleeps, passes or waits. A thread
# that never does one of those runs to its end right away. mruby can't pause a Fiber while C code is below
# it on the stack (inside sort_by or a C callback, for instance); there the sleep is skipped instead.
class Thread
  class << self
    attr_accessor :abort_on_exception
    def main = (@main ||= allocate.__main)
    def current = @current || main
    def list = [main] + (@list || [])
    def start(*args, &block) = new(*args, &block)
    alias fork start
    def pass = __pause
    def stop = (current.__stopped = true; __pause)
    def exit = current.kill
    def critical = false
    def critical=(v); v; end

    def __add(thread)
      unless @list
        @list = []
        class << Graphics
          alias_method :__vx_thread_update, :update
          def update = (Thread.__run_all; __vx_thread_update)
        end
      end
      @list << thread
    end

    def __run_all
      return if @current
      @list.each { |t| t.__step }
      @list.delete_if { |t| !t.alive? }
    end

    # Leave the thread that's running until its next turn. False in the main thread.
    def __pause
      return false unless @current
      Fiber.yield
      true
    rescue FiberError
      false
    end

    attr_writer :current
  end

  attr_accessor :priority, :abort_on_exception, :__stopped

  def initialize(*args, &block)
    Kernel.raise ThreadError, 'must be called with a block' unless block
    @locals = {}
    @alive = true
    @priority = 0
    @fiber = Fiber.new do
      begin
        catch(self) { @value = block.call(*args) }
      rescue Exception => e
        @error = e
      end
      @alive = false
    end
    Thread.__add(self)
    __step
  end

  def __main = (@locals = {}; @alive = true; @priority = 0; self)

  def __step
    return if !@alive || @__stopped || (@wake && Graphics.__ms < @wake)
    @wake = nil
    before = Thread.current
    Thread.current = self
    begin
      @fiber.resume
    ensure
      Thread.current = before.equal?(Thread.main) ? nil : before
    end
    if @error && !@joined
      puts "Thread stopped: #{@error.class}: #{@error.message}"
      Kernel.raise @error if Thread.abort_on_exception || @abort_on_exception
    end
  end

  def __sleep(seconds) = (@wake = seconds && Graphics.__ms + (seconds * 1000).to_i; @__stopped = seconds.nil?; Thread.__pause)

  def join(limit = nil)
    @joined = true
    till = limit && Graphics.__ms + (limit * 1000).to_i
    while @alive
      return nil if till && Graphics.__ms >= till
      @wake = nil if Thread.current.equal?(self)
      Thread.current.equal?(Thread.main) ? __step : Thread.__pause
      Graphics.update if @alive && @wake && Thread.current.equal?(Thread.main)   # asleep: keep the screen alive
    end
    Kernel.raise @error if @error
    self
  end

  def value = (join; @value)
  def alive? = @alive
  def stop? = !@alive || !!(@__stopped || @wake)
  def status = @alive ? (stop? ? 'sleep' : 'run') : @error ? nil : false
  def wakeup = (@wake = nil; @__stopped = false; self)
  def run = wakeup
  def kill
    @alive = false
    throw(self) if Thread.current.equal?(self)
    self
  end
  alias exit kill
  alias terminate kill
  def raise(*args) = Thread.current.equal?(self) ? Kernel.raise(*args) : kill
  def [](key) = @locals[key.to_sym]
  def []=(key, value)
    @locals[key.to_sym] = value
  end
  def key?(key) = @locals.key?(key.to_sym)
  def keys = @locals.keys
  def group = nil
end unless defined?(Thread)

class Mutex
  def locked? = !!@owner
  def try_lock = @owner ? false : (@owner = Thread.current; true)
  def lock
    raise ThreadError, 'deadlock; recursive locking' if @owner.equal?(Thread.current)
    until try_lock
      @owner.equal?(Thread.main) || !@owner.alive? ? @owner = nil : Thread.__pause || @owner.__step
    end
    self
  end
  def unlock = (@owner = nil; self)
  def synchronize
    lock
    begin
      yield
    ensure
      unlock
    end
  end
  def sleep(time = nil) = (unlock; Kernel.sleep(time || 0); lock)
end unless defined?(Mutex)

module Kernel
  alias_method :__vx_sleep, :sleep
  def sleep(time = nil)
    t = Thread.current
    return __vx_sleep(time) if t.equal?(Thread.main)
    t.__sleep(time)
    time.to_i
  end
  private :sleep, :__vx_sleep
end
