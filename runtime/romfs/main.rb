# Development boot (the runtime has the same game boot built in; this adds the tests).

if File.exist?("tests/data.rb")
  %w[data sprites].each do |name|
    begin
      eval(File.read("tests/#{name}.rb"))
    rescue => e
      puts "#{name}: #{e.class}: #{e.message}"
      e.backtrace.to_a.first(4).each { |l| puts "  #{l}" }
    end
  end
else
  scripts = load_data("Data/Scripts.rvdata2")
  puts "#{scripts.size} script sections"
  scripts.each do |id, name, code|
    src = Zlib::Inflate.inflate(code)
    next if src.empty?
    eval(src, TOPLEVEL_BINDING, name.to_s.empty? ? "Section#{id}" : name)
  end
end
