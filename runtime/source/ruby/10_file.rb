# Ruby half of File/Dir (the C half is source/rgss/io.c).

class IO
  def puts(*args)
    args = [''] if args.empty?
    args.flatten.each { |a| s = a.to_s; write(s.end_with?("\n") ? s : s + "\n") }
    nil
  end

  def print(*args) = write(*args)

  def <<(s)
    write(s)
    self
  end

  def each_line
    while (line = gets)
      yield line
    end
    self
  end

  def readlines
    lines = []
    each_line { |l| lines << l }
    lines
  end

  def rewind
    self.pos = 0
    0
  end
end

class File < IO
  SEPARATOR = '/'
  ALT_SEPARATOR = '\\'
  PATH_SEPARATOR = ';'
  FNM_SYSCASE = 0
  FNM_NOESCAPE = 1
  FNM_PATHNAME = 2
  FNM_DOTMATCH = 4
  FNM_CASEFOLD = 8
  FNM_EXTGLOB = 16

  attr_reader :path

  def self.open(path, mode = 'r', *_rest)
    f = new(path, mode)
    return f unless block_given?
    begin
      yield f
    ensure
      f.close
    end
  end

  # Windows text mode, which RGSS games rely on: reads without 'b' turn CRLF into LF.
  CRLF = 13.chr + 10.chr
  LF = 10.chr
  alias_method :__c_initialize, :initialize
  alias_method :__c_read, :read
  alias_method :__c_gets, :gets
  private :__c_initialize

  def initialize(path, mode = 'r', *rest)
    __c_initialize(path, mode, *rest)
    m = mode.is_a?(String) ? mode : 'r'
    @__text = !m.include?('b') && !m.start_with?('w') && !m.start_with?('a')
  end

  def binmode
    @__text = false
    self
  end

  def read(*args)
    s = __c_read(*args)
    @__text && args.empty? && s ? s.gsub(CRLF, LF) : s
  end

  def gets
    s = __c_gets
    @__text && s && s.end_with?(CRLF) ? s[0...-2] + LF : s
  end

  def self.read(path, *_) = open(path, 'r') { |f| f.read }
  def self.binread(path, *_) = open(path, 'rb') { |f| f.read }
  def self.write(path, data, *_) = open(path, 'wb') { |f| f.write(data) }
  def self.binwrite(path, data, *_) = write(path, data)
  def self.readlines(path, *_) = open(path, 'r') { |f| f.readlines }

  def self.foreach(path, &block)
    open(path, 'r') { |f| f.each_line(&block) }
  end

  def self.basename(path, suffix = nil)
    base = path.to_s.split(%r{[\\/]}).last || ''
    if suffix == '.*'
      i = base.rindex('.')
      base = base[0...i] if i && i > 0
    elsif suffix && base.end_with?(suffix) && base != suffix
      base = base[0...-suffix.size]
    end
    base
  end

  def self.extname(path)
    base = basename(path)
    i = base.rindex('.')
    i.nil? || i == 0 ? '' : base[i..]
  end

  def self.dirname(path)
    p = path.to_s
    i = p.rindex(%r{[\\/]})
    return '.' unless i
    i == 0 ? p[0] : p[0...i]
  end

  def self.join(*parts) = parts.flatten.map(&:to_s).join('/').gsub(%r{/+}, '/')
  def self.expand_path(path, _dir = nil) = path.to_s
  def self.absolute_path(path, _dir = nil) = path.to_s
end

class Dir
  def self.pwd = '.'
  def self.getwd = '.'
  def self.chdir(*) = 0
end
