//! 以全程里程估算能源成本，分攤至分且不遺失尾差。
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.trip-cost";
pub(crate) const HELP: &str = r#"估算行車費用與分攤。request 為 JSON 字串，例如 {"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5"}}。km 單程公里，可用加號串接最多 32 段正數，例如 "12.5+8+3.2"，各段最多三位小數，單程合計最多 999999999.999 公里。先加總再計算來回，多段時回傳 route.legs_km 及 route.one_way_km。也可改填 odometer 如 {"start":"2700.5","end":"3000.5"}，依起訖公里讀數相減計算全程，不能同時填 km 或開啟 round_trip。vehicle 的 unit 可為 km_per_l、l_per_100km、kwh_per_100km 或 km_per_kwh，rate 為油耗或電耗，price 為每公升或每度單價，均為最多三位小數字串。選填 round_trip 預設 false、people 為含駕駛 1 至 99 人預設 1、tolls 和 parking 為全程金額字串最多兩位小數預設零，可選填 compare 比較另一台車。電車可選填 charging_loss_pct（購電量損耗百分比字串，0 至 99.99，預設 0）。energy 為行駛用量，填寫損耗時另列 charging.input_kwh 購電量與 loss_kwh 損耗，電費按購電量計。車輛可另填 rental，例如 {"days":2,"daily":"800","km_per_day":"100","excess_per_km":"3.5"}。租期 1 至 999 天，日租金最多兩位小數。每日含公里與超里程單價最多三位小數，兩者省略為不限里程，全程合併計算額度。選填 transit 如 {"fare":"120","transfer":"30"}，fare 是每人全程票價，transfer 是全員全程共用接駁費，省略為零，皆為最多兩位小數的金額字串。來回不再加倍票價。transit.cheaper 和 transit.difference 以最低自駕總額比較，平手為 tie。所有輸入使用同一幣別。"#;
const LIMIT: usize = 4096;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Trip {
    km: Option<String>,
    odometer: Option<Odometer>,
    #[serde(default)]
    round_trip: bool,
    #[serde(default = "one")]
    people: u8,
    #[serde(default = "zero")]
    tolls: String,
    #[serde(default = "zero")]
    parking: String,
    vehicle: Vehicle,
    compare: Option<Vehicle>,
    transit: Option<Transit>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Transit {
    fare: String,
    #[serde(default = "zero")]
    transfer: String,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Odometer {
    start: String,
    end: String,
}

fn one() -> u8 {
    1
}
fn zero() -> String {
    "0".into()
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Vehicle {
    unit: Unit,
    rate: String,
    price: String,
    rental: Option<Rental>,
    charging_loss_pct: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Rental {
    days: u16,
    daily: String,
    km_per_day: Option<String>,
    excess_per_km: Option<String>,
}

impl Rental {
    fn quote(&self, distance: u128) -> Result<(u128, Value)> {
        ensure!((1..=999).contains(&self.days), "租期須為 1 至 999 天");
        let days = u128::from(self.days);
        let base = days * decimal(&self.daily, 2)?;
        let (excess, overage) = match (&self.km_per_day, &self.excess_per_km) {
            (None, None) => (0, 0),
            (Some(km), Some(price)) => {
                let excess = distance.saturating_sub(days * decimal(km, 3)?);
                // 千分之一公里乘千分之一元，最後一次四捨五入到分。
                (excess, round(excess * decimal(price, 3)?, 10_000))
            }
            _ => anyhow::bail!("每日含公里和超里程單價須同時填寫或同時省略"),
        };
        Ok((
            base + overage,
            json!({
                "days":self.days, "base":fixed(base,2), "excess_km":fixed(excess,3),
                "overage":fixed(overage,2), "total":fixed(base+overage,2)
            }),
        ))
    }
}
#[derive(Deserialize)]
enum Unit {
    #[serde(rename = "km_per_l")]
    KmPerL,
    #[serde(rename = "l_per_100km")]
    Litres,
    #[serde(rename = "kwh_per_100km")]
    Kwh,
    #[serde(rename = "km_per_kwh")]
    KmPerKwh,
}

fn round(n: u128, d: u128) -> u128 {
    (n + d / 2) / d
}
fn split_cost(total: u128, people: u128) -> Vec<Value> {
    let extra = total % people;
    let mut shares = vec![];
    for (count, amount) in [
        (extra, total / people + 1),
        (people - extra, total / people),
    ] {
        if count > 0 {
            shares.push(json!({"count":count,"amount":fixed(amount,2)}));
        }
    }
    shares
}

fn estimate(car: &Vehicle, distance: u128, fees: u128, people: u128) -> Result<(u128, Value)> {
    let rate = decimal(&car.rate, 3)?;
    ensure!(rate > 0, "油耗或電耗須大於零");
    let price = decimal(&car.price, 3)?;
    // 里程、耗用率與單價以千分之一為單位。最大乘積小於 2×10^36。
    let (n, d, unit) = match car.unit {
        Unit::KmPerL => (distance, rate, "L"),
        Unit::Litres => (distance * rate, 100_000_000, "L"),
        Unit::KmPerKwh => (distance, rate, "kWh"),
        Unit::Kwh => (distance * rate, 100_000_000, "kWh"),
    };
    let (energy_cost, charging) = if let Some(pct) = &car.charging_loss_pct {
        ensure!(unit == "kWh", "只有電車可設定充電損耗");
        let loss = decimal(pct, 2)?;
        ensure!(loss < 10_000, "充電損耗須小於 100%");
        // 先將百分比的分母約入百公里電耗的分母，避免大里程與高單價相乘溢位。
        let (input, divisor) = match car.unit {
            Unit::Kwh => (n, d / 10_000 * (10_000 - loss)),
            _ => (n * 10_000, d * (10_000 - loss)),
        };
        let breakdown = json!({
            "loss_pct":fixed(loss,2),
            "input_kwh":fixed(round(input*1000,divisor),3),
            "loss_kwh":fixed(round(input*loss,divisor*10),3)
        });
        (round(input * price, divisor * 10), Some(breakdown))
    } else {
        (round(n * price, d * 10), None)
    };
    let rental = car.rental.as_ref().map(|r| r.quote(distance)).transpose()?;
    let total = fees + energy_cost + rental.as_ref().map_or(0, |(cost, _)| *cost);
    let mut result = json!({
        "energy":fixed(round(n*1000,d),3),"unit":unit,"energy_cost":fixed(energy_cost,2),
        "total":fixed(total,2),"per_km":fixed(round(total*1000,distance),2),"shares":split_cost(total,people)
    });
    if let Some(details) = charging {
        result["charging"] = details;
    }
    if let Some((_, breakdown)) = rental {
        result["rental"] = breakdown;
    }
    Ok((total, result))
}
pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "行車資料超過 4 KiB");
    let t: Trip = serde_json::from_str(input)?;
    ensure!((1..=99).contains(&t.people), "人數須為 1 至 99");
    let mut route = None;
    let distance = match (&t.km, &t.odometer) {
        (Some(km), None) => {
            let mut legs = Vec::new();
            let mut total = 0;
            for segment in km.split(['+', '＋']) {
                ensure!(legs.len() < 32, "單程最多 32 段");
                let length = decimal(segment, 3)?;
                ensure!(length > 0, "各段里程須大於零");
                total += length;
                ensure!(total < 1_000_000_000_000, "單程合計超出上限");
                legs.push(length);
            }
            if legs.len() > 1 {
                route = Some(json!({
                    "legs_km":legs.into_iter().map(|n| fixed(n,3)).collect::<Vec<_>>(),
                    "one_way_km":fixed(total, 3),
                    "round_trip":t.round_trip
                }));
            }
            total * if t.round_trip { 2 } else { 1 }
        }
        (None, Some(readings)) => {
            ensure!(!t.round_trip, "里程表讀數已涵蓋全程，不可再選來回");
            let start = decimal(&readings.start, 3)?;
            let end = decimal(&readings.end, 3)?;
            ensure!(end > start, "抵達讀數須大於出發讀數");
            end - start
        }
        _ => anyhow::bail!("請擇一提供單程公里 km 或里程表起訖讀數 odometer"),
    };
    ensure!(distance > 0, "單程里程須大於零");
    let fees = decimal(&t.tolls, 2)? + decimal(&t.parking, 2)?;
    let quote = |car| estimate(car, distance, fees, t.people.into());
    let (cost, first) = quote(&t.vehicle)?;
    let mut result = json!({"distance_km":fixed(distance,3),"fees":fixed(fees,2),"vehicle":first});
    if let Some(route) = route {
        result["route"] = route;
    }
    let mut best = (cost, "vehicle");
    if let Some(car) = &t.compare {
        let (other, second) = quote(car)?;
        if other < cost {
            best = (other, "compare");
        }
        result["compare"] = second;
        result["difference"] = json!(fixed(cost.abs_diff(other), 2));
        result["cheaper"] = json!(if cost == other {
            "tie"
        } else if cost < other {
            "vehicle"
        } else {
            "compare"
        });
    }
    if let Some(transit) = &t.transit {
        let people = u128::from(t.people);
        let tickets = decimal(&transit.fare, 2)? * people;
        let transfer = decimal(&transit.transfer, 2)?;
        let total = tickets + transfer;
        let cheaper = match total.cmp(&best.0) {
            std::cmp::Ordering::Less => "transit",
            std::cmp::Ordering::Equal => "tie",
            std::cmp::Ordering::Greater => best.1,
        };
        result["transit"] = json!({
            "tickets":fixed(tickets,2), "transfer":fixed(transfer,2), "total":fixed(total,2),
            "shares":split_cost(total,people), "best_car":best.1,
            "difference":fixed(total.abs_diff(best.0),2), "cheaper":cheaper
        });
    }
    Ok(result)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut data = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --trip-cost [JSON|-]\n{HELP}");
            return Ok(());
        }
        None | Some("-") => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut data)?;
        }
        Some(text) => data.push_str(text),
    }
    println!("{}", calculate(&data)?);
    Ok(())
}
