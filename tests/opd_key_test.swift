// SPDX-License-Identifier: BSD-2-Clause-Patent
import Foundation
@main struct Tests {
 static func main() {
 var n=0,miss=0
 for bias in [true,false] {
  let cfg=OPDEngineConfig(enableDynamicHitBias:bias)
  for scale in stride(from:0.85,through:1.30,by:0.05){
   let w=32.0*scale,h=38.0*scale
   let keys=["t","h","e","a"].enumerated().map { i,c in
    OPDEngineKeyRect(id:c,primaryChar:c,isLetter:true,hitFrame:CGRect(x:Double(i%2)*(w+2),y:Double(i/2)*(h+2),width:w,height:h))
   }
   for p in [CGPoint(x:-6,y:12),CGPoint(x:w/2,y:-8),CGPoint(x:2*w+8,y:12),CGPoint(x:-2,y:-2)] {
     if OPDDynamicHitTester.hitTest(point:p,keys:keys,recentContext:"th",config:cfg) != nil {miss+=1};n+=1
    }
    for k in keys {
    for x in [0.1,w/2,w-0.1] { for y in [0.1,h/2,h-0.1] {
     let pt=CGPoint(x:k.hitFrame.minX+x,y:k.hitFrame.minY+y)
     precondition(OPDDynamicHitTester.hitTest(point:pt,keys:keys,recentContext:"th",config:cfg)?.id==k.id);n+=1
    }}
   }
   for dx in [5.0,16.0] {
    let m=OPDKeyStrokeStateMachine(config:cfg)
    let down=CGPoint(x:w-1,y:h/2),end=CGPoint(x:w-1+dx,y:h/2)
    _=m.handleTouchDown(touchID:1,point:down,timestamp:1,keys:keys)
    _=m.handleTouchMove(touchID:1,point:end,timestamp:1.03,keys:keys)
    let acts=m.handleTouchUp(touchID:1,point:end,timestamp:1.06,keys:keys)
    guard case .emitChar(let id,_,_,_)=acts.first else {fatalError()}
    precondition(id==(dx<8 ? "t":"h"));n+=1
   }
  }
 }
 precondition(miss == 0)
 print("cases",n,"false hits",miss)
 }
}
