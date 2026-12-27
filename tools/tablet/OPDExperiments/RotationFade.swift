// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import QuartzCore
final class Rotation: NSObject {
 var last = Int(CGDisplayRotation(CGMainDisplayID()))
 var overlay: NSWindow?
 @objc func changed(_ note: Notification) {
   let id=CGMainDisplayID(), angle=Int(CGDisplayRotation(id))
   let delta=(angle-last+360)%360
   last=angle
   guard delta != 0, CGDisplayIsBuiltin(id) != 0, !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion,
         let s=NSScreen.screens.first(where:{ ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == id }),
         UserDefaults(suiteName:"org.unixnu.OPDTouchControl")?.object(forKey:"RotationAnimation") as? Bool != false else { return }
   overlay?.orderOut(nil)
   let w=NSPanel(contentRect:s.frame,styleMask:[.nonactivatingPanel,.borderless],backing:.buffered,defer:false)
   w.isOpaque=false;w.backgroundColor = .clear;w.ignoresMouseEvents=true;w.hasShadow=false
   w.level = .floating;w.collectionBehavior=[.canJoinAllSpaces,.transient,.fullScreenAuxiliary,.ignoresCycle]
   let blur=NSVisualEffectView(frame:NSRect(origin:.zero,size:s.frame.size))
   blur.material = .hudWindow;blur.blendingMode = .behindWindow;blur.state = .active
   blur.wantsLayer=true
   let veil=CAGradientLayer()
   veil.frame=blur.bounds.insetBy(dx:-s.frame.width,dy:-s.frame.height)
   veil.colors=[NSColor.clear.cgColor,NSColor.white.withAlphaComponent(0.16).cgColor,NSColor.clear.cgColor]
   veil.startPoint=CGPoint(x:0.25,y:0.25);veil.endPoint=CGPoint(x:0.75,y:0.75)
   blur.layer?.addSublayer(veil)
   w.contentView=blur;w.alphaValue=0.55;w.orderFrontRegardless();overlay=w
   let spin=CABasicAnimation(keyPath:"transform.rotation.z")
   spin.fromValue=(delta==270 ? -1.0:1.0)*Double.pi/2;spin.toValue=0;spin.duration=0.30
   spin.timingFunction=CAMediaTimingFunction(name:.easeOut);veil.add(spin,forKey:"turn")
   NSAnimationContext.runAnimationGroup({ctx in
     ctx.duration=0.30;ctx.timingFunction=CAMediaTimingFunction(name:.easeInEaseOut)
     w.animator().alphaValue=0
   },completionHandler:{ [weak self] in w.orderOut(nil);if self?.overlay === w {self?.overlay=nil} })
 }
}
let a=NSApplication.shared
a.setActivationPolicy(.prohibited)
let r=Rotation()
NotificationCenter.default.addObserver(r,selector:#selector(Rotation.changed(_:)),name:NSApplication.didChangeScreenParametersNotification,object:nil)
a.run()
