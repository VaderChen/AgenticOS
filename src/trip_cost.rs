//! 以全程里程估算能源成本，分攤至分且不遺失尾差。
use crate::fixed_decimal::{decimal, fixed};
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.trip-cost";
pub(crate) const HELP: &str = r#"估算行車費用與分攤。request 為 JSON 字串，例如 {"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5"}}。km 單程公里，vehicle 的 unit 可為 km_per_l、l_per_100km 或 kwh_per_100km，rate 為油耗或電耗，price 為每公升或每度單價，均為最多三位小數字串。選填 round_trip 預設 false、people 為含駕駛 1 至 99 人預設 1、tolls 和 parking 為全程金額字串最多兩位小數預設零，可選填 compare 比較另一台車。所有輸入使用同一幣別。"#;
const LIMIT: usize = 4096;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Trip {
    km: String,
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
}
#[derive(Deserialize)]
enum Unit {
    #[serde(rename = "km_per_l")]
    KmPerL,
    #[serde(rename = "l_per_100km")]
    Litres,
    #[serde(rename = "kwh_per_100km")]
    Kwh,
}

fn round(n: u128, d: u128) -> u128 {
    (n + d / 2) / d
}
fn estimate(car: &Vehicle, distance: u128, fees: u128, people: u128) -> Result<(u128, Value)> {
    let rate = decimal(&car.rate, 3)?;
    ensure!(rate > 0, "油耗或電耗須大於零");
    let price = decimal(&car.price, 3)?;
    // 里程、耗用率與單價以千分之一為單位。最大乘積小於 2×10^36。
    let (n, d, unit) = match car.unit {
        Unit::KmPerL => (distance, rate, "L"),
        Unit::Litres => (distance * rate, 100_000_000, "L"),
        Unit::Kwh => (distance * rate, 100_000_000, "kWh"),
    };
    let energy_cost = round(n * price, d * 10);
    let total = fees + energy_cost;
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
    Ok((
        total,
        json!({"energy":fixed(round(n*1000,d),3),"unit":unit,"energy_cost":fixed(energy_cost,2),
 "total":fixed(total,2),"per_km":fixed(round(total*1000,distance),2),"shares":shares}),
    ))
}
pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "行車資料超過 4 KiB");
    let t: Trip = serde_json::from_str(input)?;
    ensure!((1..=99).contains(&t.people), "人數須為 1 至 99");
    let distance = decimal(&t.km, 3)? * if t.round_trip { 2 } else { 1 };
    ensure!(distance > 0, "單程里程須大於零");
    let fees = decimal(&t.tolls, 2)? + decimal(&t.parking, 2)?;
    let quote = |car| estimate(car, distance, fees, t.people.into());
    let (cost, first) = quote(&t.vehicle)?;
    let mut result = json!({"distance_km":fixed(distance,3),"fees":fixed(fees,2),"vehicle":first});
    if let Some(car) = &t.compare {
        let (other, second) = quote(car)?;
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
