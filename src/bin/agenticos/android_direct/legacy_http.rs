//! Android 選用的 Apache HTTP 參數與路由。只處理記憶體內的設定，未開啟通訊端。
use super::*;

const ABSTRACT: &str = "Lorg/apache/http/params/AbstractHttpParams;";
const HTTP_PARAMS: &str = "Lorg/apache/http/params/HttpParams;";
const PARAMS: &str = "Lorg/apache/http/params/BasicHttpParams;";
const REGISTRY: &str = "Lorg/apache/http/protocol/HttpRequestHandlerRegistry;";
const CONTEXT: &str = "Lorg/apache/http/protocol/BasicHttpContext;";
const PROCESSOR: &str = "Lorg/apache/http/protocol/BasicHttpProcessor;";
const SERVICE: &str = "Lorg/apache/http/protocol/HttpService;";
const REUSE: &str = "Lorg/apache/http/impl/NoConnectionReuseStrategy;";
const FACTORY: &str = "Lorg/apache/http/impl/DefaultHttpResponseFactory;";
const RESPONSE: &str = "Lorg/apache/http/protocol/ResponseContent;";
const REQUEST_HOOK: &str = "Lorg/apache/http/HttpRequestInterceptor;";
const RESPONSE_HOOK: &str = "Lorg/apache/http/HttpResponseInterceptor;";

#[derive(Clone, Default)]
pub(super) struct Processor {
    requests: Vec<u32>,
    responses: Vec<u32>,
}

// 完全相符優先。萬用字元只能在起點或終點，選取最長者，等長時前綴優先。
fn rank(route: &str, uri: &str) -> Option<(bool, usize, bool)> {
    let exact = route == uri;
    let prefix = route.strip_suffix('*').is_some_and(|s| uri.starts_with(s));
    let suffix = route.strip_prefix('*').is_some_and(|s| uri.ends_with(s));
    (exact || prefix || suffix).then(|| (exact, route.encode_utf16().count(), prefix))
}

impl App {
    fn http_key(&self, id: u32, key: u32) -> Result<Option<usize>> {
        let items = &self.obj(id)?.items;
        Ok(items
            .chunks_exact(2)
            .position(|pair| self.equal(pair[0], key))
            .map(|i| i * 2))
    }
    fn http_entry(&mut self, id: u32, key: u32, value: Option<u32>) -> Result<u32> {
        if let Some(at) = self.http_key(id, key)? {
            let pairs = &mut self.obj_mut(id)?.items;
            let previous = pairs[at + 1];
            if let Some(v) = value {
                pairs[at + 1] = v;
            } else {
                pairs.drain(at..at + 2);
            }
            return Ok(previous);
        }
        if let Some(v) = value {
            self.charge(8)?;
            self.obj_mut(id)?.items.extend([key, v]);
        }
        Ok(0)
    }
    fn http_parameters(
        &mut self,
        id: u32,
        name: &str,
        params: &[u32],
        delegate: bool,
    ) -> Result<u64> {
        match (name, params) {
            ("clear", []) => {
                self.obj_mut(id)?.items.clear();
                return Ok(0);
            }
            ("copy" | "clone", []) => {
                let copy = self.named(PARAMS, "")?;
                self.charge(self.obj(id)?.items.len() * 4)?;
                self.obj_mut(copy)?.items = self.obj(id)?.items.clone();
                return Ok(copy.into());
            }
            _ => (),
        }
        let (&key, tail) = params.split_first().context("缺少 HTTP 參數名稱")?;
        let at = if delegate {
            None
        } else {
            self.http_key(id, key)?
        };
        let old = if delegate && !name.starts_with("set") {
            self.invoke(
                &Member::new(
                    HTTP_PARAMS,
                    "getParameter",
                    "(Ljava/lang/String;)Ljava/lang/Object;",
                ),
                &[id, key],
                0x72,
            )? as u32
        } else {
            at.map(|i| self.obj(id).map(|o| o.items[i + 1]))
                .transpose()?
                .unwrap_or(0)
        };
        let kind = match name {
            "setIntParameter" | "getIntParameter" => "I",
            "setBooleanParameter"
            | "getBooleanParameter"
            | "isParameterTrue"
            | "isParameterFalse" => "Z",
            "setLongParameter" | "getLongParameter" => "J",
            "setDoubleParameter" | "getDoubleParameter" => "D",
            _ => "",
        };
        let raw = || match tail {
            [lo, hi] => Ok(u64::from(*hi) << 32 | u64::from(*lo)),
            [v] => Ok(u64::from(*v)),
            [] if name == "isParameterTrue" || name == "isParameterFalse" => Ok(0),
            _ => bail!("HTTP 參數長度不符"),
        };
        match name {
            "getParameter" => Ok(old.into()),
            "removeParameter" => {
                self.http_entry(id, key, None)?;
                Ok(at.is_some().into())
            }
            "isParameterSet" | "isParameterSetLocally" => Ok((old != 0).into()),
            "setParameter" => {
                self.http_entry(id, key, Some(raw()? as u32))?;
                Ok(id.into())
            }
            _ if !kind.is_empty() && name.starts_with("set") => {
                let value = self.box_result(kind, raw()?)?;
                if delegate {
                    return self.invoke(&Member::new(HTTP_PARAMS,"setParameter","(Ljava/lang/String;Ljava/lang/Object;)Lorg/apache/http/params/HttpParams;"),&[id,key,value],0x72);
                }
                self.http_entry(id, key, Some(value))?;
                Ok(id.into())
            }
            _ if !kind.is_empty() => {
                let value = if old == 0 {
                    raw()?
                } else {
                    let obj = self.obj(old)?;
                    if !reflection::BOXES.contains(&(kind, obj.ty.as_str())) {
                        return self
                            .exception("Ljava/lang/ClassCastException;", "HTTP 參數型別不符");
                    }
                    if kind == "Z" {
                        u64::from(obj.text == "true")
                    } else {
                        obj.scalar
                    }
                };
                Ok(if name == "isParameterFalse" {
                    u64::from(value == 0)
                } else {
                    value
                })
            }
            _ => bail!("尚未支援此 HTTP 參數操作"),
        }
    }
    fn process_hooks(&mut self, id: u32, m: &Member, params: &[u32]) -> Result<u64> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        let response =
            name.contains("Response") || sig.starts_with("(Lorg/apache/http/HttpResponse");
        let state = self
            .http_processors
            .get_mut(&id)
            .context("未初始化的 HTTP 處理器")?;
        let list = if response {
            &mut state.responses
        } else {
            &mut state.requests
        };
        match (name, params) {
            (
                "addInterceptor" | "addRequestInterceptor" | "addResponseInterceptor",
                [callback, ..],
            ) => {
                if *callback == 0 {
                    return Ok(0);
                }
                let index = params.get(1).map_or(list.len(), |&x| x as usize);
                if index > list.len() {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "攔截器位置越界");
                }
                ensure!(list.len() < 4096, "攔截器過多");
                list.insert(index, *callback);
                self.charge(4)?;
            }
            ("getRequestInterceptorCount" | "getResponseInterceptorCount", []) => {
                return Ok(list.len() as u64);
            }
            ("getRequestInterceptor" | "getResponseInterceptor", [index]) => {
                if let Some(&v) = list.get(*index as usize) {
                    return Ok(v.into());
                }
                return self.exception("Ljava/lang/IndexOutOfBoundsException;", "攔截器位置越界");
            }
            ("clearRequestInterceptors" | "clearResponseInterceptors", []) => list.clear(),
            ("clearInterceptors", []) => *state = Processor::default(),
            ("process", [message, ctx]) => {
                let key = Member::new(
                    if response {
                        RESPONSE_HOOK
                    } else {
                        REQUEST_HOOK
                    },
                    "process",
                    sig,
                );
                for hook in list.clone() {
                    self.invoke(&key, &[hook, *message, *ctx], 0x72)?;
                }
            }
            ("copy" | "clone", []) => {
                let new = state.clone();
                self.charge(4 * (new.requests.len() + new.responses.len()))?;
                let copy = self.named(PROCESSOR, "")?;
                self.http_processors.insert(copy, new);
                return Ok(copy.into());
            }
            _ => bail!("尚未支援此 HTTP 攔截器操作"),
        }
        Ok(0)
    }

    pub(super) fn legacy_http(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, params) = args.split_first().context("缺少 HTTP 接收物件")?;
        let (owner, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        ensure!(
            self.lookup_method(
                owner,
                name,
                sig,
                reflection::MethodQuery::Jni { is_static: false }
            )?
            .is_some(),
            "SDK 未宣告此 HTTP 方法"
        );
        match (owner, name, params) {
            ("Lorg/apache/http/HttpVersion;", "<init>", [major, minor]) => {
                let protocol = self.string("HTTP")?;
                return self.legacy_http(
                    &Member::new(
                        "Lorg/apache/http/ProtocolVersion;",
                        "<init>",
                        "(Ljava/lang/String;II)V",
                    ),
                    &[id, protocol, *major, *minor],
                );
            }
            ("Lorg/apache/http/ProtocolVersion;", "<init>", [protocol, major, minor]) => {
                if *protocol == 0 || (*major as i32) < 0 || (*minor as i32) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "協定與版本無效");
                }
                let title = format!("{}/{major}.{minor}", self.obj(*protocol)?.text);
                let val = self.obj_mut(id)?;
                val.text = title;
                val.listener = *protocol;
                val.scalar = (u64::from(*major) << 32) | u64::from(*minor);
            }
            (
                "Lorg/apache/http/HttpVersion;" | "Lorg/apache/http/ProtocolVersion;",
                "getProtocol" | "getMajor" | "getMinor",
                [],
            ) => {
                let val = self.obj(id)?;
                return Ok(match name {
                    "getProtocol" => val.listener.into(),
                    "getMajor" => val.scalar >> 32,
                    _ => val.scalar & 0xffff_ffff,
                });
            }
            (PARAMS | ABSTRACT | CONTEXT | REGISTRY | FACTORY | REUSE | RESPONSE, "<init>", []) => {
                self.obj(id)?;
            }
            (REUSE, "keepAlive", [_, _]) => return Ok(0),
            (PARAMS | ABSTRACT, _, _) => {
                return self.http_parameters(id, name, params, owner == ABSTRACT);
            }
            (CONTEXT, "setAttribute", [k, v]) => {
                self.http_entry(id, *k, Some(*v))?;
            }
            (CONTEXT, "removeAttribute", [k]) => return Ok(self.http_entry(id, *k, None)?.into()),
            (CONTEXT, "getAttribute", [k]) => {
                if let Some(at) = self.http_key(id, *k)? {
                    return Ok(self.obj(id)?.items[at + 1].into());
                }
            }
            (REGISTRY, "register", [key, handler]) => {
                if *key == 0 || *handler == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少路由或處理器");
                }
                self.http_entry(id, *key, Some(*handler))?;
            }
            (REGISTRY, "unregister", [key]) => {
                self.http_entry(id, *key, None)?;
            }
            (REGISTRY, "lookup", [uri]) => {
                if *uri == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少請求路徑");
                }
                let path = self.obj(*uri)?.text.split('?').next().unwrap_or("");
                let mut best = None;
                for pair in self.obj(id)?.items.chunks_exact(2) {
                    if let Some(order) = rank(&self.obj(pair[0])?.text, path)
                        && best.is_none_or(|(r, _)| r < order)
                    {
                        best = Some((order, pair[1]));
                    }
                }
                return Ok(best.map_or(0, |(_, value)| value.into()));
            }
            (PROCESSOR, "<init>", []) => {
                self.http_processors.insert(id, Processor::default());
            }
            (PROCESSOR, _, _) => return self.process_hooks(id, m, params),
            (SERVICE, "<init>", [processor, strategy, factory]) => {
                if params.contains(&0) {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少 HTTP 服務元件");
                }
                self.charge(20)?;
                self.obj_mut(id)?.items = vec![*processor, *strategy, *factory, 0, 0];
            }
            (SERVICE, "getParams", []) => {
                return Ok((*self.obj(id)?.items.get(4).context("未初始化的 HTTP 服務")?).into());
            }
            (
                SERVICE,
                "setHandlerResolver"
                | "setParams"
                | "setHttpProcessor"
                | "setConnReuseStrategy"
                | "setResponseFactory",
                [v],
            ) => {
                let index = match name {
                    "setHttpProcessor" => 0,
                    "setConnReuseStrategy" => 1,
                    "setResponseFactory" => 2,
                    "setHandlerResolver" => 3,
                    _ => 4,
                };
                if index < 3 && *v == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少 HTTP 服務元件");
                }
                *self
                    .obj_mut(id)?
                    .items
                    .get_mut(index)
                    .context("未初始化的 HTTP 服務")? = *v;
            }
            _ => bail!("尚未支援此選用 HTTP 操作"),
        }
        Ok(0)
    }
}
