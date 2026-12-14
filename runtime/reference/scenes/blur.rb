o=[]
mk=proc{|w,h| b=Bitmap.new(w,h); h.times{|y| w.times{|x| b.set_pixel(x,y,Color.new((x*37+y*11)%256,(x*5+y*71)%256,(x*x+y*y)%256,255))}}; b}
dump=proc{|n,b| o << "#{n} #{b.width} #{b.height} " + (0...b.height).map{|y| (0...b.width).map{|x| c=b.get_pixel(x,y); "%02x%02x%02x%02x"%[c.red,c.green,c.blue,c.alpha]}.join}.join}
b=mk.call(12,10); dump.call("src",b); b.blur; dump.call("blur",b)
b=Bitmap.new(12,10); b.set_pixel(5,5,Color.new(255,0,0,255)); b.fill_rect(8,2,3,3,Color.new(0,200,0,128)); dump.call("srcA",b); b.blur; dump.call("blurA",b)
# which source pixel lands where: one white dot at a time
[[41,31,30,2],[41,31,30,3],[41,31,90,4],[64,48,120,16],[64,48,10,5]].each{|w,h,a,d|
 b=Bitmap.new(w,h); b.fill_rect(b.rect,Color.new(0,0,0,255)); b.fill_rect(w/2+8,h/2,2,2,Color.new(255,255,255,255)); b.radial_blur(a,d); dump.call("dot#{a}_#{d}",b)
 b=mk.call(w,h); b.radial_blur(a,d); dump.call("rad#{a}_#{d}",b)
 b=Bitmap.new(w,h); h.times{|y| w.times{|x| b.set_pixel(x,y,Color.new(x*255/(w-1),y*255/(h-1),0,255))}}; b.radial_blur(a,d); dump.call("ramp#{a}_#{d}",b)}
b=Bitmap.new(640,480); b.fill_rect(0,0,320,480,Color.new(200,100,50,255)); t=Time.now; b.radial_blur(120,16); o<<"time #{Time.now-t}"
File.open("out.txt","wb"){|f| f.write(o.join("\n"))}
