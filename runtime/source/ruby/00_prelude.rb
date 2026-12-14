# RGSS3 pieces written in Ruby. Precompiled to bytecode at build time (see the Makefile)
# and loaded before any game script. C-side classes (Bitmap, Sprite, ...) already exist here.

module Kernel
  # mruby keeps puts/print/p in mruby-io, which the 3DS build leaves out. On PC, RGSS's p and
  # print show a message box; here they go to the bottom screen and log.txt.
  def print(*args) = __vxace_write(args.join)

  def puts(*args)
    args = [''] if args.empty?
    args.flatten.each { |a| s = a.to_s; __vxace_write(s.end_with?("\n") ? s : s + "\n") }
    nil
  end

  def p(*args)
    args.each { |a| __vxace_write(a.inspect + "\n") }
    args.size <= 1 ? args.first : args
  end

  # RGSS3 runs the game inside rgss_main; F12 (reset) restarts the block. There's no F12 here.
  def rgss_main
    yield
  end

  # Stops script execution but keeps the screen updating.
  def rgss_stop
    loop { Graphics.update }
  end

  private :print, :puts, :p, :__vxace_write, :rgss_main, :rgss_stop
end

class Font
  class << self
    attr_accessor :default_name, :default_size, :default_bold, :default_italic,
                  :default_shadow, :default_outline, :default_color, :default_out_color

    # Fonts come from the game's Fonts folder (or the runtime's built-in one).
  end

  self.default_name = ['VL Gothic', 'Verdana', 'Arial', 'Courier New']
  self.default_size = 24
  self.default_bold = false
  self.default_italic = false
  self.default_shadow = false
  self.default_outline = true
  self.default_color = Color.new(255, 255, 255, 255)
  self.default_out_color = Color.new(0, 0, 0, 128)

  attr_accessor :name, :size, :bold, :italic, :outline, :shadow
  attr_reader :color, :out_color

  def initialize(name = Font.default_name, size = Font.default_size)
    @name = name
    @size = size
    @bold = Font.default_bold
    @italic = Font.default_italic
    @outline = Font.default_outline
    @shadow = Font.default_shadow
    @color = Font.default_color.dup
    @out_color = Font.default_out_color.dup
  end

  def initialize_copy(other)
    super
    @color = other.color.dup
    @out_color = other.out_color.dup
  end

  # RGSS3 copies the values in rather than keeping the caller's object.
  def color=(c)
    @color.set(c)
  end

  def out_color=(c)
    @out_color.set(c)
  end
end

class Bitmap
  def font
    @font ||= Font.new
  end

  def font=(f)
    @font = f.dup
  end

  # Placeholders until the font renderer exists: nothing is drawn, sizes are estimates.
  unless method_defined?(:draw_text)
    def draw_text(*)
      __vxace_warn_once('Bitmap#draw_text')
      nil
    end

    def text_size(str)
      s = font.size
      Rect.new(0, 0, str.to_s.size * s / 2, s)
    end
  end
end

# String#encode: mruby-encoding has no transcoder. Everything here is UTF-8 or binary,
# so re-tag the bytes as the target encoding and, when asked, replace invalid sequences.
class String
  unless method_defined?(:encode)
    def encode(*args)
      opts = args.last.is_a?(Hash) ? args.pop : {}
      target = args.first || "UTF-8"
      s = dup
      begin
        s.force_encoding(target)
      rescue
        s.force_encoding("UTF-8")
      end
      return s if !(opts[:invalid] || opts[:undef]) || s.valid_encoding?
      rep = opts[:replace] || "\uFFFD"
      out = ""
      b = s.bytes
      i = 0
      n = b.size
      while i < n
        c = b[i]
        len = c < 0x80 ? 1 : c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0
        ok = len > 0 && i + len <= n && (1...len).all? { |k| (b[i + k] & 0xC0) == 0x80 }
        if ok
          out << s.byteslice(i, len)
          i += len
        else
          out << rep
          i += 1
        end
      end
      out.force_encoding(target) rescue out
      out
    end
  end
  def encode!(*args); replace(encode(*args)); end unless method_defined?(:encode!)
end

# Marshal support for Time, in CRuby's 8-byte format (UTC, to the microsecond). Games keep times in
# their saves, and saving fails without this.
class Time
  def _dump(_limit = -1)
    t = getutc
    y = t.year - 1900
    raise ArgumentError, "year too big to marshal: #{t.year} UTC" if y < 0 || y > 0xffff
    us = t.usec
    [((y & 3) << 14) | ((t.month - 1) << 10) | (t.day << 5) | t.hour,
     0x8000 | (utc? ? 0x4000 : 0) | (y >> 2),
     us & 0xffff, (t.min << 10) | (t.sec << 4) | (us >> 16)].pack("v4")
  end

  def self._load(data)
    a, b, c, d = data.unpack("v4")
    return at(a | (b << 16), c | (d << 16)) if b < 0x8000   # Ruby 1.6 and older
    t = gm((((b & 0x3fff) << 2) | (a >> 14)) + 1900, ((a >> 10) & 15) + 1, (a >> 5) & 31, a & 31,
           d >> 10, (d >> 4) & 63, ((d & 15) << 16) | c)
    b & 0x4000 != 0 ? t : t.getlocal
  end
end

# Time#strftime: mruby-time doesn't provide it. Covers the common directives.
class Time
  unless method_defined?(:strftime)
    STRFTIME_DAYS = %w[Sunday Monday Tuesday Wednesday Thursday Friday Saturday]
    STRFTIME_MONTHS = %w[January February March April May June July August September October November December]
    def strftime(fmt)
      fmt.to_s.gsub(/%([-0^]?)([a-zA-Z%])/) do
        flag = $1
        d = $2
        pad = lambda { |v, w| flag == "-" ? v.to_s : v.to_s.rjust(w, "0") }
        r = case d
            when "Y" then year.to_s
            when "C" then pad.call(year / 100, 2)
            when "y" then pad.call(year % 100, 2)
            when "m" then pad.call(month, 2)
            when "d" then pad.call(day, 2)
            when "e" then day.to_s.rjust(2, " ")
            when "j" then pad.call(yday, 3)
            when "H" then pad.call(hour, 2)
            when "I" then pad.call((hour % 12).zero? ? 12 : hour % 12, 2)
            when "l" then ((hour % 12).zero? ? 12 : hour % 12).to_s.rjust(2, " ")
            when "M" then pad.call(min, 2)
            when "S" then pad.call(sec, 2)
            when "L" then pad.call(usec / 1000, 3)
            when "N" then pad.call(usec * 1000, 9)
            when "p" then hour < 12 ? "AM" : "PM"
            when "P" then hour < 12 ? "am" : "pm"
            when "A" then STRFTIME_DAYS[wday]
            when "a" then STRFTIME_DAYS[wday][0, 3]
            when "B" then STRFTIME_MONTHS[month - 1]
            when "b", "h" then STRFTIME_MONTHS[month - 1][0, 3]
            when "u" then (wday.zero? ? 7 : wday).to_s
            when "w" then wday.to_s
            when "s" then to_i.to_s
            when "z" then o = utc_offset.to_i; (o < 0 ? "-" : "+") + pad.call(o.abs / 3600, 2) + pad.call(o.abs % 3600 / 60, 2)
            when "Z" then zone.to_s
            when "F" then strftime("%Y-%m-%d")
            when "T", "X" then strftime("%H:%M:%S")
            when "D", "x" then strftime("%m/%d/%y")
            when "R" then strftime("%H:%M")
            when "c" then strftime("%a %b %e %H:%M:%S %Y")
            when "%" then "%"
            else "%" + flag + d
            end
        flag == "^" ? r.upcase : r
      end
    end
  end
end

class Module
  unless method_defined?(:private_class_method)
    def private_class_method(*names)
      names = names.flatten
      singleton_class.__send__(:private, *names) unless names.empty?
      nil
    end

    def public_class_method(*names)
      names = names.flatten
      singleton_class.__send__(:public, *names) unless names.empty?
      nil
    end
  end
end

# Encoding names are plain strings here (mruby-encoding); scripts mostly just pass them around.
module Encoding
  UTF_16LE = 'UTF-16LE' unless const_defined?(:UTF_16LE)
  SHIFT_JIS = 'Shift_JIS' unless const_defined?(:SHIFT_JIS)
  # Same order as CRuby's first entries: ASCII-8BIT, UTF-8, US-ASCII, UTF-16BE, UTF-16LE...
  LIST = ['ASCII-8BIT', 'UTF-8', 'US-ASCII', 'UTF-16BE', 'UTF-16LE', 'UTF-32BE', 'UTF-32LE', 'Shift_JIS'].freeze

  def self.list = LIST
  def self.default_external = 'UTF-8'
  def self.default_internal = nil
  def self.find(name) = name.to_s

  class Converter
    def initialize(from, to, *_opts)
      @from = from.to_s.upcase
      @to = to.to_s.upcase
    end

    def convert(str)
      return str.dup unless @to == 'UTF-8'
      case @from
      when 'UTF-16LE' then utf16_to_utf8(str, 'v')
      when 'UTF-16BE' then utf16_to_utf8(str, 'n')
      else str.dup
      end
    end

    private

    def utf16_to_utf8(str, fmt)
      units = str.unpack("#{fmt}*")
      out = []
      i = 0
      while i < units.size
        u = units[i]
        if u >= 0xD800 && u < 0xDC00 && i + 1 < units.size
          out << (((u - 0xD800) << 10) + (units[i + 1] - 0xDC00) + 0x10000)
          i += 2
        else
          out << u
          i += 1
        end
      end
      out.pack('U*')
    end
  end
end

# Ruby's FileTest: the same queries as File's class methods (looked up when called, since File
# is defined natively).
module FileTest
  def self.exist?(path) File.exist?(path) end
  def self.exists?(path) File.exist?(path) end
  def self.file?(path) File.file?(path) end
  def self.directory?(path) File.directory?(path) end
  def self.size(path) File.size(path) end
  def self.size?(path) File.file?(path) && (s = File.size(path)) > 0 ? s : nil end
  def self.zero?(path) File.file?(path) && File.size(path) == 0 end
end
