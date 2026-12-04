use crate::http::Http;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    io::Read,
    sync::{Arc, atomic::AtomicBool},
    time::{Duration, Instant},
};

const SEARCH: &str = "https://geocoding-api.open-meteo.com/v1/search";
const PLACE: &str = "https://geocoding-api.open-meteo.com/v1/get";
const FORECAST: &str = "https://api.open-meteo.com/v1/forecast";

#[derive(Serialize, Deserialize)]
struct Place {
    id: u64,
    name: String,
    latitude: f64,
    longitude: f64,
    #[serde(default)]
    country_code: String,
    #[serde(default)]
    admin1: String,
    #[serde(default)]
    feature_code: String,
}

fn get(http: &Http, url: &str, params: &[(&str, &str)]) -> Result<Value> {
    let reply = http.send(|c| c.get(url).query(params))?;
    ensure!(
        reply.status().is_success(),
        "天氣服務回傳 HTTP {}",
        reply.status()
    );
    let mut body = vec![];
    reply.take(65537).read_to_end(&mut body)?;
    ensure!(body.len() <= 65536, "天氣服務回覆過大");
    Ok(serde_json::from_slice(&body)?)
}

fn client(until: Option<Instant>, stop: Option<Arc<AtomicBool>>) -> Result<Http> {
    let mut http = Http::new(Default::default())?;
    let deadline = Instant::now() + Duration::from_secs(15);
    http.deadline = Some(until.map_or(deadline, |t| t.min(deadline)));
    http.operation_stop = stop;
    Ok(http)
}

pub(crate) fn lookup(
    location: &str,
    country: &str,
    locale: &str,
    until: Option<Instant>,
    stop: Option<Arc<AtomicBool>>,
) -> Result<Value> {
    let location = location.trim();
    let country = country.trim().to_ascii_uppercase();
    ensure!(
        !location.is_empty() && location.len() <= 160,
        "請提供城市名稱"
    );
    ensure!(
        country.is_empty()
            || (country.len() == 2 && country.bytes().all(|b| b.is_ascii_uppercase())),
        "國碼須為兩個英文字母"
    );
    let http = client(until, stop)?;
    let lang = locale.split('-').next().unwrap_or("en");
    let place: Place = if let Some(id) = location.strip_prefix("id:") {
        let id = id.parse::<u64>().context("地點編號無效")?.to_string();
        serde_json::from_value(get(&http, PLACE, &[("id", &id), ("language", lang)])?)?
    } else {
        let mut params = vec![("name", location), ("count", "8"), ("language", lang)];
        if !country.is_empty() {
            params.push(("countryCode", &country));
        }
        #[derive(Deserialize)]
        struct Matches {
            #[serde(default)]
            results: Vec<Place>,
        }
        let Matches { mut results } = serde_json::from_value(get(&http, SEARCH, &params)?)?;
        if results.iter().any(|p| p.feature_code.starts_with("PPL")) {
            results.retain(|p| p.feature_code.starts_with("PPL"));
        }
        if results.len() != 1 {
            return Ok(
                json!({"status":if results.is_empty() {"location_not_found"} else {"choose_location"},"candidates":results}),
            );
        }
        results.remove(0)
    };
    ensure!(
        country.is_empty() || place.country_code == country,
        "查到的地點與國碼不符"
    );
    let (lat, lon) = (place.latitude.to_string(), place.longitude.to_string());
    let forecast = get(
        &http,
        FORECAST,
        &[
            ("latitude", &lat),
            ("longitude", &lon),
            ("timezone", "auto"),
            ("forecast_days", "7"),
            (
                "current",
                "temperature_2m,relative_humidity_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m",
            ),
            (
                "daily",
                "weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max",
            ),
        ],
    )?;
    ensure!(
        forecast["current"]["temperature_2m"].is_number()
            && forecast["current"]["time"].is_string(),
        "天氣服務缺少當地氣溫或時間"
    );
    Ok(
        json!({"status":"ok","source":"Open-Meteo","source_url":"https://open-meteo.com/",
        "place":place,"timezone":forecast["timezone"],"current":forecast["current"],"current_units":forecast["current_units"],
        "daily":forecast["daily"],"daily_units":forecast["daily_units"]}),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        io::{BufRead, BufReader, ErrorKind, Write},
        net::{Ipv4Addr, TcpListener},
        sync::{atomic::Ordering, mpsc},
        thread,
    };

    #[test]
    fn stops_waiting_for_weather_response_headers_and_body() -> Result<()> {
        for with_headers in [false, true] {
            let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
            let url = format!("http://{}/weather", listener.local_addr()?);
            let stop = Arc::new(AtomicBool::new(false));
            let http = client(
                Some(Instant::now() + Duration::from_secs(4)),
                Some(stop.clone()),
            )?
            .loopback()?;
            let (finished, observed) = mpsc::channel();
            let worker = thread::spawn(move || finished.send(get(&http, &url, &[])));
            let (mut stream, _) = listener.accept()?;
            stream.set_read_timeout(Some(Duration::from_secs(2)))?;
            let mut request = BufReader::new(&stream);
            let mut line = String::new();
            assert!(request.read_line(&mut line)? > 0);
            assert!(line.starts_with("GET /weather "));
            loop {
                line.clear();
                assert!(request.read_line(&mut line)? > 0);
                if line == "\r\n" {
                    break;
                }
            }
            if with_headers {
                stream.write_all(
                    b"HTTP/1.1 200 OK\r\nContent-Length: 25\r\nConnection: close\r\n\r\n{",
                )?;
                assert!(observed.recv_timeout(Duration::from_millis(100)).is_err());
            }
            stop.store(true, Ordering::Release);
            let error = observed.recv_timeout(Duration::from_secs(1))?.unwrap_err();
            assert_eq!(
                error.downcast_ref::<std::io::Error>().unwrap().kind(),
                ErrorKind::ConnectionAborted
            );
            match stream.read(&mut [0]) {
                Ok(0) => {}
                Err(error) if error.kind() == ErrorKind::ConnectionReset => {}
                result => anyhow::bail!("天氣查詢停止後連線仍開啟：{result:?}"),
            }
            worker.join().unwrap()?;
        }
        Ok(())
    }
}
