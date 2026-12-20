// 模擬外部檢視器從本機開啟單檔。只觀察網頁事件和畫面，觸控由模擬器送入。
import UIKit
import WebKit

@main
final class Host: UIResponder, UIApplicationDelegate {
    func application(_ app: UIApplication, configurationForConnecting session: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let config = UISceneConfiguration(name: nil, sessionRole: session.role)
        config.delegateClass = Scene.self
        return config
    }
}

final class Scene: UIResponder, UIWindowSceneDelegate, WKScriptMessageHandler {
    var window: UIWindow?
    private let log = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("state.json")

    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        guard let text = message.body as? String else { return }
        try? text.write(to: log, atomically: true, encoding: .utf8)
    }

    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options: UIScene.ConnectionOptions) {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        let script = #"""
        (()=>{
          let seed=115, sequence=0
          Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
          for(const event of ['load','pointerdown','pointerup','pointercancel']){
            window.addEventListener(event,()=>requestAnimationFrame(()=>{
              const controls={}
              for(const el of document.querySelectorAll('[data-do]')){
                const {x,y,width,height}=el.getBoundingClientRect()
                controls[el.dataset.do]=[x+width/2,y+height/2,width,height,el.textContent.trim()]
              }
              webkit.messageHandlers.state.postMessage(JSON.stringify({
                event,sequence:++sequence,controls,scale:visualViewport.scale,
                selected:document.querySelector('.pick')?.dataset.do||'',
                discarded:document.querySelectorAll('.river .tile').length
              }))
            }),true)
          }
        })()
        """#
        config.userContentController.add(self, name: "state")
        config.userContentController.addUserScript(WKUserScript(source: script, injectionTime: .atDocumentStart,
                                                               forMainFrameOnly: true))
        let host = UIWindow(windowScene: scene as! UIWindowScene)
        let controller = UIViewController()
        let web = WKWebView(frame: host.bounds, configuration: config)
        web.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        web.scrollView.contentInsetAdjustmentBehavior = .never
        controller.view.addSubview(web)
        host.rootViewController = controller
        window = host
        host.makeKeyAndVisible()
        let file = Bundle.main.url(forResource: "game", withExtension: "html")!
        web.loadFileURL(file, allowingReadAccessTo: file)
    }
}
