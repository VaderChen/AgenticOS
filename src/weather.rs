use crate::http::Http;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    io::Read,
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

pub(crate) fn lookup(
    location: &str,
    country: &str,
    locale: &str,
    until: Option<Instant>,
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
    let mut http = Http::new(Default::default())?;
    let deadline = Instant::now() + Duration::from_secs(15);
    http.deadline = Some(until.map_or(deadline, |t| t.min(deadline)));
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
