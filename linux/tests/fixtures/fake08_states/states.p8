pico-8 cartridge // http://www.pico-8.com
version 41
__lua__
-- everything a cart can hold that a save state must bring back
cartdata("thimsy_states")
local hidden=0
local bag=setmetatable({n=0},{__index=function(t,k) return "?"..k end,__add=function(a,b) a.n+=b return a end})
local function counter() local c=0 return function() c+=1 return c end end
local tick=counter()
things={} score=0 due=t()+30
function mk(x) local o={x=x,y=0} o.up=function(s) s.y=(s.y+s.x)%90 end o.me=o return o end
for i=1,12 do add(things,mk(i)) end
co=cocreate(function() local i=0 while true do i+=1 for _,v in ipairs(things) do v.x=v.x%9+1 if (_%4==0) yield(i) end end end)
menuitem(1,"add 100",function() score+=100 end)
function _init() music(0) end
function _update60()
 hidden+=1 bag+=1 tick()
 local ok,v=coresume(co) cv=v
 for o in all(things) do o:up() assert(o.me==o) end
 if (btnp(4)) score+=1 sfx(1)
 if (btn(1)) score+=0.25
 if (btnp(4) and btnp(5)) extcmd("pause")
 if (t()>due) due=t()+2 dset(0,dget(0)+1) sfx(2)
 junk={} for i=1,40 do junk[i]={i,"s"..i} end
end
function _draw()
 cls(1) for o in all(things) do circfill(o.x*12,o.y,3,o.x) end
 local _ENV=setmetatable({q=rnd(9)},{__index=_ENV})
 print(hidden.." "..bag.n.." "..bag.zz.." "..tick().." "..score.." "..tostr(cv),2,100,7)
 print(t().." "..due.." "..dget(0).." "..q,2,110,7)
end
__sfx__
010a00000c0530000018000000000c0530000000000000000c053000000c003000000c0530000000000000000c0530000018000000000c0530000000000000000c053000000c003000000c053000000000000000
010600002405028050300500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
010600001065510655106551060510605000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
010a0000180501a0501c0501d0501f0502105023050240502405023050210501f0501d0501c0501a05018050180501a0501c0501d0501f0502105023050240502405023050210501f0501d0501c0501a05018050
__music__
03 00034344
