# Direct versions of the Array and Hash iterators that mruby only has in Enumerable. Those work for
# anything with an `each`, but build a temporary array for every element, and RGSS games call them
# hundreds of times a frame. CRuby also has its own for Array (or walks one without the copies).
# `ary = self` because `self[i]` is always a full method call, while `ary[i]` is one instruction.
# Results are the same. An Array subclass with an `each` of its own still gets that `each`.
class Array
  def each(&block)
    return to_enum(:each) unless block
    ary = self
    i = 0
    while i < ary.size
      yield ary[i]
      i += 1
    end
    self
  end

  def collect(&block)
    return to_enum(:collect) unless block
    res = []
    ary = self
    i = 0
    while i < ary.size
      res << yield(ary[i])
      i += 1
    end
    res
  end
  alias map collect

  def select(&block)
    return to_enum(:select) unless block
    res = []
    ary = self
    i = 0
    while i < ary.size
      v = ary[i]
      res << v if yield(v)
      i += 1
    end
    res
  end
  alias filter select

  def reject(&block)
    return to_enum(:reject) unless block
    res = []
    ary = self
    i = 0
    while i < ary.size
      v = ary[i]
      res << v unless yield(v)
      i += 1
    end
    res
  end

  def find_all(&block)
    return super unless block && instance_of?(Array)
    res = []
    ary = self
    i = 0
    while i < ary.size
      v = ary[i]
      res << v if yield(v)
      i += 1
    end
    res
  end

  def any?(*pat, &block)
    return super unless pat.empty? && instance_of?(Array)
    ary = self
    i = 0
    if block
      while i < ary.size
        return true if yield(ary[i])
        i += 1
      end
    else
      while i < ary.size
        return true if ary[i]
        i += 1
      end
    end
    false
  end

  def all?(*pat, &block)
    return super unless pat.empty? && instance_of?(Array)
    ary = self
    i = 0
    if block
      while i < ary.size
        return false unless yield(ary[i])
        i += 1
      end
    else
      while i < ary.size
        return false unless ary[i]
        i += 1
      end
    end
    true
  end

  def each_with_index(&block)
    return super unless block && instance_of?(Array)
    ary = self
    i = 0
    while i < ary.size
      yield ary[i], i
      i += 1
    end
    self
  end

  def detect(ifnone = nil, &block)
    return super unless block && instance_of?(Array)
    ary = self
    i = 0
    while i < ary.size
      v = ary[i]
      return v if yield(v)
      i += 1
    end
    ifnone.call unless ifnone.nil?
  end

  # With a block and at most a starting value; the forms that name a method go to Enumerable.
  def inject(*args, &block)
    return super unless block && args.size < 2 && instance_of?(Array)
    ary = self
    i = 0
    if args.empty?
      return nil if ary.size == 0
      res = ary[0]
      i = 1
    else
      res = args[0]
      return super if res.is_a?(Symbol)
    end
    while i < ary.size
      res = yield(res, ary[i])
      i += 1
    end
    res
  end
  alias reduce inject
end

class Hash
  def each_key(&block)
    return to_enum(:each_key) unless block
    list = keys
    i = 0
    n = list.size
    while i < n
      yield list[i]
      i += 1
    end
    self
  end

  def each_value(&block)
    return to_enum(:each_value) unless block
    list = values
    i = 0
    n = list.size
    while i < n
      yield list[i]
      i += 1
    end
    self
  end
end
