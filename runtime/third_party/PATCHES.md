# Local changes to third-party code

Re-apply these when updating a library.

## mruby 4.1.0 (`mruby/`, cloned from tag 4.1.0)

### `lib/mruby/build/command.rb`: Windows paths read as regex backreferences

`Command::Mrbc#run` built mrbc's `-o` option with `String#sub(regex, string)`. In a replacement string, `\1` means
"group 1". A Windows path such as `C:\Users\1name\...` therefore lost its `\1`, mrbc couldn't open
`C:\Usersname\...`, and the build failed on the first gem. The fix uses the block form, which takes the
replacement literally:

```ruby
# before
opt = opt.sub(/\s-o-(?=\s|\z)/, %Q[ -o "#{filename tmpout}"])
# after
opt = opt.sub(/\s-o-(?=\s|\z)/) { %Q[ -o "#{filename tmpout}"] }
```

This is an upstream bug. It hits any Windows user whose path has a backslash followed by a digit, so it's worth
reporting to mruby.

## All local mruby changes as one patch: `mruby-local.patch`

The `mruby/` submodule's working tree holds uncommitted changes. `mruby-local.patch` (made with `git diff` inside
`mruby/`) has all of them, so they survive a fresh clone. `build_mruby.cmd` applies it automatically to an unpatched checkout.
To do it by hand, check out tag 4.1.0, then run this inside `mruby/`:

```sh
git apply ../mruby-local.patch
```

Regenerate the file after changing anything in `mruby/`: `git diff > ../mruby-local.patch`.

What it changes, besides the `command.rb` fix above:

- `include/mruby/proc.h`: an env's stack length has 10 bits instead of 8 and the block index 5 instead of 7
  (it is 1..16), so a method can have up to 1023 local variables, as in mruby 3. `codegen.c` allows 0x3ff.
- `include/mruby/ops.h`, `mrbgems/mruby-compiler/include/mrc_ops.h`, `src/vm.c`, both `codedump.c`: a new
  instruction at the end of the table, `OP_JMPW` (a 24-bit signed jump), so existing opcode numbers don't change.
- `mrbgems/mruby-compiler/src/codegen.c`, long jumps: when a jump doesn't fit OP_JMP's 16 bits, `generate_code`
  compiles everything again with that scope (found by the order scopes are created in) using OP_JMPW, and
  conditional jumps as the opposite test hopping over an OP_JMPW. OP_JMPUW and the optional-argument jump table
  (OP_ENTER skips 3 bytes per entry) keep the short form. Prism's local variable lists are no longer freed after
  their first use, so the second pass sees them. The end of a chain of pending jumps is stored as 0, not as the
  offset back to address 0, which didn't fit once a method was past 32 KB (any `break` in a `while` there).
- `mrbgems/mruby-compiler/src/mruby_compat.c`: a compiled-bytecode cache on the SD card, keyed by a hash of the
  source (`mrb_compat_set_cache_dir`), with a size cap and hit/miss/time counters (`mrb_compat_cache_stats`,
  `mrb_compat_set_clock`). Compile failures are always logged, because eval reduces them to a bare "codegen error".
- `mrbgems/mruby-eval/src/eval.c`: `binding_eval_prepare` returns its parse when the code defines no new
  top-level variables, and `create_proc_from_string` reuses it, so most evals compile once rather than twice.
  Plain `eval(string)` also keeps its compiled irep in memory (up to 512 entries, sources up to 4 KB), because the
  SD card cache costs about 250 ms per lookup on hardware. The key includes the calling scope's irep and class, since
  the VM's constant cache is keyed by irep address. `mrb_eval_cache_stats` counts hits and misses.
- `mrbgems/mruby-compiler/src/codegen.c`: code inside an `eval` is optimized, except at its own top level. Upstream turns
  the optimizer off for everything an eval compiles, and RGSS games load all their scripts through eval, so every `+`, `<`,
  `==` and `[]` in them was a full method call instead of one instruction.
- `mrbgems/mruby-pack/src/pack.c`: with `MRB_USE_BIGINT`, unpacking 32-bit unsigned and 64-bit values returns a
  Bignum, as Ruby 1.9 does, rather than raising. Packing one takes its low bits, as CRuby does, where upstream raised.
- `src/class.c`: `initialize`, `initialize_copy` and `respond_to_missing?` defined on a singleton class stay public,
  as in CRuby (`def self.initialize`).
- `src/class.c`: `mrb_class_name` returns a terminated string. Class names share their buffer with the names of nested
  classes, which wrote `::` over the terminator, so `Outer::Inner` became `Outer::Inner::`. Upstream bug, worth reporting.
- `src/kernel.c`: a bare `raise` re-raises `$!`, as in CRuby, rather than raising a blank RuntimeError.
- `src/load.c`: each place that rejects an irep record logs why (`LOADFAIL`) to stderr.
- `src/symbol.c`: the symbol hash table grows with the number of symbols and stores full links. Upstream has 256 fixed
  buckets and 8-bit links, and scans the whole table when a link doesn't fit, so every name lookup slowed down as a
  game created symbols (45x at 40,000 symbols on PC). Worth reporting to mruby.
- `src/class.c`, `include/mruby.h`, `include/mruby/internal.h`: make large lookup caches usable. The method
  cache hashes with the high bits of a product, so 4096 entries fill evenly, and `cache_mids` (a small
  bit set of cached method names) lets `def` skip scanning the cache for a name it can't hold. The sizes are set in
  `mruby_config/3ds.rb` and repeated in the Makefile's `MRUBY_DEFINES`; they change `mrb_state`, so both must match.
- `src/gc.c`: collections without long stops. When free object slots run out, upstream runs a full collection first,
  which on a game's ~360,000 objects stops everything for ~0.4 s on a New 3DS, every ~2.3 s. Now a minor collection
  runs instead (`gc_refill`), and a major one is spread over later allocations (`MAJOR_GC_STEP`, `MAJOR_GC_PACE`)
  instead of ending in a full one past 10,000 objects (`MAJOR_GC_TOOMANY`). Because minor collections never free dead
  objects that survived once, and a few of those can own megabytes, a major one also starts when total allocated bytes
  (`mrb_vxace_live_bytes`, set by the runtime) grow by 8 MB. A failed allocation in mid-sweep now also tries a full
  collection before giving up.
- `src/vm.c`: the load profiler's hook (see below).
- `src/vm.c`, `src/class.c`, `src/gc.c`, `include/`: cheaper method calls (see below).

### `src/vm.c`: load profiler hook

The runtime's profiler (`source/prof.c`) has to see which Ruby line is running during a long load. A sampler
thread can't read the VM's state safely while it runs, so it sets the global `mrb_vxace_prof_pending` instead. At
the next method call (`L_SENDB_SYM`), the VM calls `mrb_vxace_prof_cb(mrb)`, which walks the call stack on the
VM's own thread. The check is one predicted-false branch on a volatile int.

### Cheaper method calls

A game makes ~14,000 method calls per frame, and calling, looking up and returning was about 45% of the CPU time.

- `L_SENDB_SYM` first tries a short route: fewer than 15 plain arguments, a block that is already a proc, and a method
  found in the method cache. Anything else, and every error, goes to `L_SEND_FULL`, upstream's code, which starts over.
- `attr_reader` and `attr_writer` methods run without a call frame. So do C functions marked `MRB_MT_LEAF` (`size`,
  `empty?`, `nil?`, `!`, `freeze`), which read only `self`. Only mark functions that take no arguments, can't raise
  and call nothing back. A game that redefines one of them gets its own version, since the mark belongs to the method entry.
- `!=` on numbers, symbols, `nil`, `true` and `false` is answered directly (upstream: a call to `!=`, and
  often one to `==`). A redefined `==` on `nil`, `true` or `false` is still used.
- `OP_ENTER`, plain returns and `yield` have short routes for methods and blocks with only required arguments.
- Objects backed by C data (`Sprite`, `Window`, `Time`...) keep instance variables in object shapes like other objects.
- `mrb_callinfo` is 32 bytes on 32-bit targets, so finding a frame is a shift. **This changes a public struct: after editing
  mruby's headers, delete the old `.o`/`.a` files under `mruby/build`, or objects with different layouts get linked together.**

- `L_SEND_PLAIN`: the commonest call (a public Ruby method, found in the cache, no block) skips the checks the others need.
  `mrb_cache_entry.plain` marks such methods.

### Other interpreter shortcuts

- `src/variable.c`, `mrb_iv_shape_index` in `internal.h`: an object shape with more than 4 variables gets its own small hash
  table once it has been searched 32 times. It replaces upstream's shared instance-variable cache (`MRB_IV_CACHE_SIZE`),
  which had to be checked and refilled for every object layout.
- `gv_cache` (`src/variable.c`, `OP_GETGV`): remembers where a global variable's value is. Emptied when a global is created,
  removed or made virtual.
- `frozen_lit` (`src/vm.c`): `"text".freeze` gives the same frozen String each time instead of a new one, as CRuby has done
  since 2.1. Game scripts call it ~300 times per frame. A redefined `String#freeze` is respected.
- `method_epoch` goes up whenever a cached method may have changed, so anything that depends on a method can check one number.
- `mrb_vm_forget_irep` drops what is cached for a piece of bytecode when it's freed, since another may get its address.

### Compiled scripts (`MRB_VXACE_JIT`)

`source/jit.c` translates busy Ruby methods to ARM code; `source/jit_stubs.s` has the routines they share. Read the comment
at the top of `jit.c` first. mruby's side, all behind the define `MRB_VXACE_JIT` (set in `mruby_config/3ds.rb` and the Makefile):

- `src/vm.c`: counts how often each method, block and loop is entered, and has it compiled at 250 (`MRB_JIT_HOT`).
  `L_JIT_FRAME`, `L_JIT_RESUME` and `L_JIT_RUN` move to compiled code. It comes back for any instruction it can't do; after
  that one, `retry_table` in place of `optable` sends the interpreter to `L_JIT_RETRY`, which goes back again.
- `mrb_callinfo.native_ret`: where compiled code goes on when a frame returns. Every other place that pushes a frame must clear it.
- `mrb_irep` has five more fields, the code and where each instruction is in it.
- `mrbgems/mruby-compiler/src/cdump.c`: the ireps of mruby's own Ruby code aren't `const`, so they can be compiled too.
- `const_epoch` goes up whenever a constant may have changed, like `method_epoch`.

To run without it, make an empty file `sd:/rpgcia/vxace3ds/nojit`. `tests/jit.rb` checks everything that gets translated:
its output has to be the same with and without the compiler, and on the PC (`mruby.exe tests/jit.rb`). Run it with
`MRB_JIT_HOT` set to 1 as well after changing the compiler.

### Ruby 1.9 behaviour that game scripts rely on

Found by comparing with the games' own engine (`reference/README.md`).

- `$!` and `$@` hold the exception being handled, and are restored when a `rescue` or `ensure` body is left, however that
  happens. Upstream leaves `$!` set, and `alias new old unless $!` (the usual way to survive F12 in VX Ace scripts) was
  skipped. The compiler records where `rescue` bodies are (`MRB_CATCH_HANDLING` entries in the handler table);
  `mrb_errinfo()` in `src/vm.c` looks up which of them is running, so nothing is done while no error happens.
- `defined?(object.method)`, `defined?(A::B::C)` and other expressions, instead of always nil (`__defined_call?`).
- `def`, `alias` and `undef` inside `def self.x` work on the class the method is written in, not on its singleton class, also
  through `eval`; inside a module's method they work on the module (`check_target_class` in `src/vm.c`). Scripts that make
  methods from note tags with `eval "def ..."` depend on it.
- `sprintf`'s width and precision count characters, not bytes, for `%s` and `%c`.
- `rand(-5)` is `rand(5)`.
- `ObjectSpace.each_object(Class)` leaves out singleton classes, and those can be compared with `<=`. Scripts look for all
  subclasses of a class this way.
- Regular expressions know `\p{Hiragana}`, `\p{Katakana}`, `\p{Han}`, `\p{Alpha}` and the like (`expand_properties` in
  `re_compile.c`).

Known to differ still: `instance_eval("def x; end")` inside a class method, and `def Other.x; def y; end; end` outside of a class,
define on the wrong one of the two classes.

### Wrong sums of big negative numbers

`mrbgems/mruby-bigint/core/bigint.c`: where `Integer` has 32 bits, adding to a negative Bignum could turn it positive
(`mpz_add_int` always set the sign when the number got a digit longer), and adding or subtracting -2**31 went wrong.
Upstream bug, worth reporting.

### Arrays as hash keys

`mrb_ary_eql_plain` and `ary_compare_plain` (`src/array.c`), used by `mrb_eql` (`src/object.c`), `Array#==` and `Array#eql?`: arrays that
hold only integers, symbols, strings, true, false and nil are compared without calling a method for every element. `mrb_equal`
doesn't call one to find that two integers or symbols differ.

`source/ruby/05_collections.rb` belongs with the method calls above: Array and Hash iterators that upstream only has in Enumerable, where
every element costs a temporary array.

## minimp3 (`minimp3/`, CC0)

Unchanged. Decodes the MP3 files some games use for music and sound effects (`source/rgss/mp3_impl.c`).

## stb_vorbis (`stb/stb_vorbis.c`)

A page position of -1 is accepted: it means that no packet ends on the page, which happens in files with a big embedded picture.
