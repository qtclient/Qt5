// wkrun <url> <timeout s> [png]: loads a page in an off-screen WKWebView, prints console + result.
import Cocoa; import WebKit
class H: NSObject, WKScriptMessageHandler, WKNavigationDelegate { let png: String?; init(_ p:String?){png=p}
 func userContentController(_ c: WKUserContentController, didReceive m: WKScriptMessage){ let s=String(describing:m.body); print(s); fflush(stdout)
  if s.contains("DONE") { if let p=png { m.webView!.takeSnapshot(with:nil){i,e in if let t=i?.tiffRepresentation,let r=NSBitmapImageRep(data:t){try? r.representation(using:.png,properties:[:])!.write(to:URL(fileURLWithPath:p))} else {print("snap",e as Any)}; exit(0)} } else { exit(0) } } }
 func webView(_ w: WKWebView, didFail n: WKNavigation!, withError e: Error){print("FAIL",e);exit(2)}
 func webView(_ w: WKWebView, didFailProvisionalNavigation n: WKNavigation!, withError e: Error){print("FAIL",e);exit(2)} }
let a=CommandLine.arguments; let app=NSApplication.shared; app.setActivationPolicy(.prohibited)
let cfg=WKWebViewConfiguration(); cfg.websiteDataStore = .nonPersistent(); let h=H(a.count>3 ? a[3]:nil); cfg.userContentController.add(h,name:"out")
cfg.userContentController.addUserScript(WKUserScript(source:"window.out=s=>webkit.messageHandlers.out.postMessage(String(s));for(const k of['log','warn','error','debug','info']){const f=console[k];console[k]=(...x)=>{out(k+': '+x.join(' '));f.apply(console,x)}};addEventListener('error',e=>out('onerror '+e.message));addEventListener('unhandledrejection',e=>out('reject '+(e.reason?.stack||e.reason)));",injectionTime:.atDocumentStart,forMainFrameOnly:false))
let w=WKWebView(frame:NSRect(x:0,y:0,width:960,height:704),configuration:cfg); w.navigationDelegate=h
w.perform(Selector(("_setWindowOcclusionDetectionEnabled:")), with: nil)
let win=NSWindow(contentRect:NSRect(x: -20000,y: -20000,width:960,height:704),styleMask:.borderless,backing:.buffered,defer:false); win.contentView=w; win.orderBack(nil)
w.load(URLRequest(url:URL(string:a[1])!)); DispatchQueue.main.asyncAfter(deadline:.now()+Double(a[2])!){print("TIMEOUT");exit(3)}; app.run()
