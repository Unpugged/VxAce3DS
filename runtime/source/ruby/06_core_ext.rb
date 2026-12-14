# Small core methods that Ruby 1.9 has and mruby doesn't. Integer#[] is in C (rgss/types.c), since games
# call it in loops.
class Integer
  def ord; self; end unless method_defined?(:ord)
  def pred; self - 1; end unless method_defined?(:pred)
  def magnitude; abs; end unless method_defined?(:magnitude)
  def numerator; self; end unless method_defined?(:numerator)
  def denominator; 1; end unless method_defined?(:denominator)
  def coerce(other)
    other.is_a?(Integer) ? [other, self] : [Float(other), to_f]
  end unless method_defined?(:coerce)
end

class Float
  def coerce(other)
    [Float(other), self]
  end unless method_defined?(:coerce)
end

module Kernel
  # Ruby 1.9's safety levels never do anything in RGSS.
  def taint; self; end unless method_defined?(:taint)
  def untaint; self; end unless method_defined?(:untaint)
  def tainted?; false; end unless method_defined?(:tainted?)
  def trust; self; end unless method_defined?(:trust)
  def untrust; self; end unless method_defined?(:untrust)
  def untrusted?; false; end unless method_defined?(:untrusted?)
  def =~(_other); nil; end unless method_defined?(:=~)
  def display; print(to_s); nil; end unless method_defined?(:display)
  def warn(*msgs); puts(*msgs) unless msgs.empty?; nil; end unless method_defined?(:warn)
end
