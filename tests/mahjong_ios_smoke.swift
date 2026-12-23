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
          // 由檢視器觀察詳解實際停留時間與第一張牌，避免把模擬器命令的啟動時間算進去。
          let shown=0,closed=0
          new MutationObserver(()=>{
            if(document.querySelector('.analysis[open]'))shown ||= performance.now()
            else if(shown){
              closed ||= performance.now()
              const tile=document.querySelector('.river .tile')
              if(tile){
                webkit.messageHandlers.state.postMessage(JSON.stringify({
                  event:'autoplay',sequence:++sequence,scale:visualViewport.scale,
                  elapsed:closed-shown,delay:performance.now()-closed,discard:tile.title,discarded:document.querySelectorAll('.river .tile').length
                }))
                shown=closed=0
              }
            }
          }).observe(document,{subtree:true,childList:true,attributes:true,attributeFilter:['open']})
          for(const event of ['load','pointerdown','pointerup','pointercancel']){
            window.addEventListener(event,()=>requestAnimationFrame(()=>{
              const controls={}
              for(const el of document.querySelectorAll('[data-do],.analysis[open] button')){
                const {x,y,width,height}=el.getBoundingClientRect()
                controls[el.dataset.do||'backToTable']=[x+width/2,y+height/2,width,height,el.textContent.trim()]
              }
              webkit.messageHandlers.state.postMessage(JSON.stringify({
                event,sequence:++sequence,controls,scale:visualViewport.scale,
                reason:document.querySelector('.lesson .why')?.textContent,
                suggestion:document.querySelector('.hand .coached')?.title,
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
