# Local changes to third-party code

Re-apply these when updating a library.

## mruby 4.1.0 (`mruby/`, cloned from tag 4.1.0)

### `lib/mruby/build/command.rb`: Windows paths read as regex backreferences

`Command::Mrbc#run` built mrbc's `-o` option with `String#sub(regex, string)`. In a replacement string, `\1` means
"group 1". A Windows path such as `C:\Users\19196\...` therefore lost its `\1`, mrbc couldn't open
`C:\Users9196\...`, and the build failed on the first gem. The fix uses the block form, which takes the
replacement literally:

```ruby
# before
opt = opt.sub(/\s-o-(?=\s|\z)/, %Q[ -o "#{filename tmpout}"])
# after
opt = opt.sub(/\s-o-(?=\s|\z)/) { %Q[ -o "#{filename tmpout}"] }
```

This is an upstream bug. It hits any Windows user whose path has a backslash followed by a digit, so it's worth
reporting to mruby.
