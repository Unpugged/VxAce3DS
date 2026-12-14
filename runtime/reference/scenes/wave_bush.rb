$out=[]; Graphics.resize_screen(320,240)
# A white picture on black: the first lit column of each row says how far it moved
w=Bitmap.new(64,48); w.fill_rect(w.rect,Color.new(255,255,255,255))
def rows(name)
  objs=[]; yield proc{|o| objs<<o; o}
  Graphics.update; Graphics.update; s=Graphics.snap_to_bitmap
  r=(0...240).map{|y| x=(0...320).find{|x| s.get_pixel(x,y).red>0}; x ? [x,s.get_pixel(x+8,y).red] : nil}
  a=r.index{|v| v}; b=r.rindex{|v| v}
  $out << "#{name} y#{a}..#{b} #{a && r[a..b].map{|v| v ? (v[1]==255 ? v[0] : "#{v[0]}:#{v[1]}") : '-'}.join(' ')}"
  objs.each{|o| o.dispose}; s.dispose
end
mk=proc{|a,&b| s=a.call(Sprite.new); s.bitmap=w; s.x=100; s.y=50; b.call(s)}
rows("default"){|a| mk.call(a){|s| $out<<[s.wave_amp,s.wave_length,s.wave_speed,s.wave_phase].inspect; s.wave_amp=20}}
rows("len40"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40}}
rows("y53"){|a| mk.call(a){|s| s.y=53; s.wave_amp=20; s.wave_length=40}}
rows("oy10"){|a| mk.call(a){|s| s.oy=10; s.wave_amp=20; s.wave_length=40}}
rows("phase90"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.wave_phase=90}}
rows("zoomy2"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.zoom_y=2}}
rows("zoomx2"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.zoom_x=2}}
rows("src"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.src_rect.set(0,20,64,20)}}
rows("mirror"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.mirror=true}}
[360,720,-360,100].each{|v| rows("speed#{v}"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=40; s.wave_speed=v; 10.times{s.update}; $out<<s.wave_phase.inspect}}}
rows("bush20z1"){|a| mk.call(a){|s| s.bush_depth=20}}
rows("bush20z2"){|a| mk.call(a){|s| s.bush_depth=20; s.zoom_y=2}}
rows("bush20wave"){|a| mk.call(a){|s| s.bush_depth=20; s.wave_amp=20;s.wave_length=40}}
rows("bush60"){|a| mk.call(a){|s| s.bush_depth=60}}
rows("wavelen0"){|a| mk.call(a){|s| s.wave_amp=20; s.wave_length=0}}
rows("waveneg"){|a| mk.call(a){|s| s.wave_amp=-20; s.wave_length=40}}
if defined?(VxAceConsole) then $out.each{|l| puts l} else File.open("out.txt","wb"){|f| f.write($out.join("\n"))} end
