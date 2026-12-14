$o=File.open("out.txt","wb"); $seen={}
def dump(name,m)
  return if $seen[m.object_id]; $seen[m.object_id]=true
  $o.puts "C #{name} #{m.class} #{m.is_a?(Class) && m.superclass}"
  (m.instance_methods(false)+m.private_instance_methods(false)).sort.each{|x| $o.puts "I #{name} #{x}"}
  (m.singleton_methods(false)+(m.singleton_class.private_instance_methods(false) rescue [])).uniq.sort.each{|x| $o.puts "S #{name} #{x}"}
  m.constants(false).sort.each{|c| begin; v=m.const_get(c); rescue Exception; $o.puts "K #{name} #{c} (broken)"; next; end
    if v.is_a?(Module) then (name=="Object" || v.name.to_s.start_with?(name+"::")) && dump(name=="Object" ? c.to_s : "#{name}::#{c}",v)
    else $o.puts "K #{name} #{c} #{v.inspect.gsub("\n"," ")[0,60]}" end } unless name!="Object" && m==Object
end
begin; dump("Object",Object); global_variables.sort.each{|g| $o.puts "G #{g}"}
rescue Exception=>e; $o.puts "ERR #{e.class} #{e.message} #{e.backtrace[0,3]}"; end
$o.close
