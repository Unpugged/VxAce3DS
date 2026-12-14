$out=[]
Graphics.resize_screen(320,240)
$pic=Bitmap.new(64,48); 48.times{|y| 64.times{|x| $pic.set_pixel(x,y,Color.new(x*4,y*5,(x*y)%256,(x<8||y<8) ? 0 : (x<16 ? 128 : 255)))}}
$bg=Bitmap.new(320,240); 15.times{|y| 20.times{|x| $bg.fill_rect(x*16,y*16,16,16,Color.new(x*12,y*16,(x+y)%2*120+40))}}
def shot(name)
  Graphics.update
  objs=[]; add=proc{|o| objs<<o; o}
  bgs=add.call(Sprite.new); bgs.bitmap=$bg; bgs.z=-10
  yield add
  Graphics.update; Graphics.update
  s=Graphics.snap_to_bitmap
  row=(0...120).map{|y| (0...160).map{|x| c=s.get_pixel(x*2,y*2); "%02x%02x%02x"%[c.red,c.green,c.blue]}.join}.join
  $out << "IMG #{name} #{row}"
  objs.reverse.each{|o| o.dispose}; s.dispose
rescue Exception
  $out << "IMGERR #{name} #{$!.class} #{$!.message}"
end
spr=proc{|add,x,y,vp| s=add.call(Sprite.new(vp)); s.bitmap=$pic; s.x=x; s.y=y; s}
shot("plain"){|a| spr.call(a,20,20); spr.call(a,120,20).opacity=100; s=spr.call(a,200,20); s.mirror=true; s=spr.call(a,20,100); s.zoom_x=2; s.zoom_y=1.5; s=spr.call(a,240,160); s.angle=30; s.ox=32;s.oy=24}
shot("tone"){|a| [[100,0,0,0],[0,-100,50,0],[0,0,0,255],[0,0,0,128],[60,-60,0,200],[-255,-255,-255,0],[255,255,255,0],[34,34,-68,170]].each_with_index{|t,i| s=spr.call(a,10+i%4*76,20+i/4*100); s.tone.set(*t)}}
shot("tonecolor"){|a| [[100,0,0,0],[0,0,0,255],[60,-60,0,200],[-50,-50,-50,128]].each_with_index{|t,i| s=spr.call(a,10+i*76,20); s.tone.set(*t); s.color.set(0,0,255,100); s=spr.call(a,10+i*76,100); s.tone.set(*t); s.opacity=120; s=spr.call(a,10+i*76,170); s.tone.set(*t); s.flash(Color.new(255,255,0,200),60)}}
shot("blend"){|a| 3.times{|b| s=spr.call(a,10+b*100,20); s.blend_type=b; s=spr.call(a,10+b*100,90); s.blend_type=b; s.tone.set(80,0,-80,100); s=spr.call(a,10+b*100,160); s.blend_type=b; s.opacity=100; s.color.set(255,0,0,128)}}
shot("vptone"){|a| v=a.call(Viewport.new(20,20,130,100)); v.tone.set(50,-50,0,0); spr.call(a,10,10,v); v=a.call(Viewport.new(160,20,130,100)); v.tone.set(0,0,0,255); spr.call(a,10,10,v); spr.call(a,40,50,v).opacity=128; v=a.call(Viewport.new(20,130,130,100)); v.tone.set(40,0,-40,128); s=spr.call(a,10,10,v); s.tone.set(0,0,0,128); spr.call(a,60,40,v); v=a.call(Viewport.new(160,130,130,100)); v.color.set(0,200,0,100); spr.call(a,10,10,v)}
shot("vptone_all"){|a| v=a.call(Viewport.new(0,0,320,240)); v.z=5; v.tone.set(0,0,0,255); spr.call(a,10,10,v); v=a.call(Viewport.new(160,0,160,240)); v.z=6; v.tone.set(-100,0,100,0)}
shot("wave"){|a| s=spr.call(a,30,20); s.wave_amp=8; s=spr.call(a,130,20); s.wave_amp=8; s.wave_length=40; s=spr.call(a,20,120); s.wave_amp=10; s.wave_length=60; s.zoom_x=2; s.zoom_y=2; s=spr.call(a,230,20); s.wave_amp=8; s.wave_phase=90; s=spr.call(a,230,120); s.wave_amp=8; s.wave_phase=90; s.src_rect.set(16,16,48,32)}
shot("wave2"){|a| s=spr.call(a,30,20); s.wave_amp=8; s.wave_speed=720; 10.times{s.update}; s=spr.call(a,130,20); s.wave_amp=8; s.wave_length=40; 10.times{s.update}; s=spr.call(a,230,20); s.wave_amp=8;s.mirror=true; s.bush_depth=20; s=spr.call(a,60,120); s.wave_amp=8; s.angle=20}
shot("bush"){|a| s=spr.call(a,30,20); s.bush_depth=20; s=spr.call(a,130,20); s.bush_depth=20; s.bush_opacity=40; s=spr.call(a,130,120); s.bush_depth=20; s.zoom_y=2; s=spr.call(a,230,20); s.src_rect.set(8,8,40,20); s.bush_depth=8}
shot("plane"){|a| p=a.call(Plane.new); p.bitmap=$pic; p.ox=10; p.oy=5; p.z=1; p.opacity=180; p.tone.set(0,0,0,255)}
shot("plane2"){|a| p=a.call(Plane.new); p.bitmap=$pic; p.zoom_x=1.5; p.zoom_y=2; p.ox=10; p.oy=5; p.z=1; p.blend_type=1; p.color.set(255,0,0,60)}
shot("vpox"){|a| v=a.call(Viewport.new(30,30,200,150)); v.ox=20; v.oy=-10; spr.call(a,10,10,v); s=spr.call(a,200,120,v); s.angle=45; v.flash(Color.new(255,255,255,128),20)}
shot("ctone"){|a| s=spr.call(a,20,20); s.tone=Tone.new(0,0,0,255); s.color=Color.new(255,255,255,255); s=spr.call(a,100,20); s.flash(nil,30); s=spr.call(a,180,20); s.flash(Color.new(255,0,0,255),4); s.update; s.update; s=spr.call(a,20,120); s.src_rect=Rect.new(10,10,100,100); s.zoom_x=-1 rescue 0}
b=Bitmap.new(40,30); 30.times{|y| 40.times{|x| b.set_pixel(x,y,Color.new((x*37+y*11)%256,(x*5+y*71)%256,(x*x+y*y)%256,255))}}; b1=b.clone; b1.blur; b2=b.clone; b2.radial_blur(120,16); b3=b.clone; b3.hue_change(100); b4=Bitmap.new(40,30); b4.gradient_fill_rect(0,0,40,30,Color.new(255,0,0,255),Color.new(0,255,0,60),true); b5=Bitmap.new(40,30); b5.stretch_blt(b5.rect,$pic,$pic.rect,200); b6=b.clone; b6.blt(-5,3,$pic,Rect.new(4,4,30,30),128)
shot("bitmaps"){|a| [b1,b2,b3,b4,b5,b6].each_with_index{|x,i| s=a.call(Sprite.new); s.bitmap=x; s.x=20+i%3*100; s.y=20+i/3*100; s.zoom_x=s.zoom_y=2}}
if defined?(VxAceConsole) then File.open("draw.txt","wb"){|f| f.write($out.join("\n"))}; puts "DRAWN #{$out.size}" else File.open("out.txt","wb"){|f| f.write($out.join("\n"))} end
