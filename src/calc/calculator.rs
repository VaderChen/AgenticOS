//! 桌面、終端機和 Agent 共用的數學運算。
use anyhow::{Result, bail};
use serde::Serialize;
use std::fmt;

mod programmer;
pub(crate) use programmer::evaluate_word;
mod units;
pub(crate) mod transfer;
pub(crate) use units::{ECONOMY, GROUPS, convert_all};

const MAX_BYTES: usize = 512;
const MAX_DEPTH: usize = 32;
const USAGE: &str = "用法  agenticos --calculate [--json] [--] '算式'\n\
  agenticos --calculate --programmer [--bits 8|16|32|64] [--base 2|8|10|16] [--signed] [--json] -- '算式'\n\
  agenticos --calculate --transfer 數值 單位 數值 單位 [可用頻寬百分比]（容量、速率、時間任兩項，預設 100）\n\
  agenticos --calculate --all-units 數值 來源單位（以 JSON 列出同類別的全部換算結果）\n\
  支援括號、四則、次方、百分比、平方根與科學記號。\n\
  sin cos tan asin acos atan 使用弧度，加 d 使用角度，例如 sind(30)、acosd(0)。\n\
  ln 為自然對數，log 為常用對數，log2 為二進位對數，exp 為自然指數。\n\
  convert(算式,來源,目標) 例如 convert(1+2,GiB,MiB)，單位區分大小寫。\n\
  mm cm m km in ft yd mi pt pc csspx / mg g kg oz lb / mL L m3 galUS tsp5 tbsp15 cup180 cup200 cup240 cup250 cupUS flozUS / C F K / ms s min h d\n\
  bit B KB MB GB TB KiB MiB GiB TiB / m2 km2 ha ft2 acre / mps kmh mph\n\
  bps kbps Mbps Gbps Tbps B/s KB/s MB/s GB/s KiB/s MiB/s GiB/s\n\
  Hz kHz MHz GHz THz / mW W kW MW GW / J kJ MJ Wh kWh MWh / Pa hPa kPa MPa mbar bar atm / deg rad turn grad arcmin arcsec\n\
  油耗 km/L L/100km mpgUS mpgUK / 電耗 km/kWh kWh/100km Wh/km mi/kWh。反向換算須大於零。\n\
  在 Linux 可用 --open 開啟原生計算機。";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    Syntax,
    DivisionByZero,
    Unit,
    Domain,
    Range,
    Limit,
}

impl Error {
    fn code(self) -> &'static str {
        match self {
            Self::Syntax | Self::Unit => "syntax",
            Self::DivisionByZero => "zero",
            Self::Domain => "domain",
            Self::Range => "range",
            Self::Limit => "limit",
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        out.write_str(match self {
            Self::Syntax => "算式格式有誤",
            Self::Unit => "不支援此單位，或來源與目標單位類別不同",
            Self::DivisionByZero => "除數不可為零",
            Self::Domain => "算式在實數範圍內無解",
            Self::Range => "超出可表示的數值範圍",
            Self::Limit => "算式過長或括號及次方嵌套過深",
        })
    }
}
impl std::error::Error for Error {}

#[derive(Serialize)]
pub struct Calculation {
    pub result: String,
    pub value: f64,
}

type Number = std::result::Result<f64, Error>;

fn finite(value: f64) -> Number {
    if value.is_nan() {
        Err(Error::Domain)
    } else if value.is_infinite() {
        Err(Error::Range)
    } else {
        Ok(value)
    }
}

// 角度先縮減到一圈內，整數直角不經近似的 π 換算。
fn trig(name: &str, value: f64) -> Number {
    use std::f64::consts::{FRAC_PI_2, PI};
    let degrees = name.ends_with('d');
    let op = name.trim_end_matches('d');
    let x = value % if degrees { 360.0 } else { std::f64::consts::TAU };
    let quarter = if degrees { 90.0 } else { FRAC_PI_2 };
    let straight = if degrees { 180.0 } else { PI };
    let right_angle = x.abs() == quarter || x.abs() == 3.0 * quarter;
    let half_turn = x == 0.0 || x.abs() == straight;
    let radians = if degrees { x.to_radians() } else { value };
    finite(match op {
        "sin" if half_turn => 0.0,
        "cos" if right_angle => 0.0,
        "tan" if right_angle => return Err(Error::Domain),
        "tan" if half_turn => 0.0,
        "sin" => radians.sin(),
        "cos" => radians.cos(),
        "tan" => radians.tan(),
        _ => return Err(Error::Syntax),
    })
}

fn scientific(name: &str, x: f64) -> Number {
    finite(match name {
        "sqrt" => x.sqrt(),
        "sin" | "cos" | "tan" | "sind" | "cosd" | "tand" => return trig(name, x),
        "asin" => x.asin(),
        "acos" => x.acos(),
        "atan" => x.atan(),
        "asind" => x.asin().to_degrees(),
        "acosd" => x.acos().to_degrees(),
        "atand" => x.atan().to_degrees(),
        "ln" | "log" | "log2" if x <= 0.0 => return Err(Error::Domain),
        "ln" => x.ln(),
        "log" => x.log10(),
        "log2" => x.log2(),
        "exp" => x.exp(),
        _ => return Err(Error::Syntax),
    })
}

struct Parser<'a>(&'a str);

impl Parser<'_> {
    fn eat(&mut self, token: &str) -> bool {
        self.0 = self.0.trim_start();
        let Some(rest) = self.0.strip_prefix(token) else {
            return false;
        };
        self.0 = rest;
        true
    }

    fn sum(&mut self, depth: usize) -> Number {
        let mut value = self.product(depth)?;
        loop {
            if self.eat("+") {
                value = finite(value + self.product(depth)?)?;
            } else if self.eat("-") {
                value = finite(value - self.product(depth)?)?;
            } else {
                return Ok(value);
            }
        }
    }

    fn product(&mut self, depth: usize) -> Number {
        let mut value = self.signed(depth)?;
        loop {
            if self.eat("*") {
                value = finite(value * self.signed(depth)?)?;
            } else if self.eat("/") {
                let divisor = self.signed(depth)?;
                if divisor == 0.0 {
                    return Err(Error::DivisionByZero);
                }
                value = finite(value / divisor)?;
            } else {
                return Ok(value);
            }
        }
    }

    fn signed(&mut self, depth: usize) -> Number {
        if depth >= MAX_DEPTH {
            return Err(Error::Limit);
        }
        if self.eat("-") {
            return Ok(-self.signed(depth + 1)?);
        }
        if self.eat("+") {
            return self.signed(depth + 1);
        }
        let mut base = self.primary(depth)?;
        while self.eat("%") {
            base /= 100.0;
        }
        if self.eat("^") {
            let exponent = self.signed(depth + 1)?;
            if base == 0.0 && exponent < 0.0 {
                return Err(Error::DivisionByZero);
            }
            return finite(base.powf(exponent));
        }
        Ok(base)
    }

    fn group(&mut self, depth: usize) -> Number {
        let value = self.sum(depth + 1)?;
        if !self.eat(")") {
            return Err(Error::Syntax);
        }
        Ok(value)
    }

    fn primary(&mut self, depth: usize) -> Number {
        if self.eat("convert") {
            if !self.eat("(") {
                return Err(Error::Syntax);
            }
            let value = self.sum(depth + 1)?;
            if !self.eat(",") {
                return Err(Error::Syntax);
            }
            let (from, rest) = self.0.split_once(',').ok_or(Error::Syntax)?;
            let (to, rest) = rest.split_once(')').ok_or(Error::Syntax)?;
            self.0 = rest;
            return units::convert(value, from.trim(), to.trim());
        }
        if self.eat("(") {
            return self.group(depth);
        }
        if self.eat("π") {
            return Ok(std::f64::consts::PI);
        }
        let name = if self.eat("√") {
            "sqrt"
        } else if self.0.starts_with(|c: char| c.is_ascii_alphabetic()) {
            let n = self.0.bytes().take_while(u8::is_ascii_alphanumeric).count();
            let (name, rest) = self.0.split_at(n);
            self.0 = rest;
            name
        } else {
            ""
        };
        match name {
            "" => {}
            "pi" => return Ok(std::f64::consts::PI),
            "e" => return Ok(std::f64::consts::E),
            _ if self.eat("(") => return scientific(name, self.group(depth)?),
            _ => return Err(Error::Syntax),
        }
        let bytes = self.0.as_bytes();
        let mut end = bytes
            .iter()
            .take_while(|byte| byte.is_ascii_digit())
            .count();
        if bytes.get(end) == Some(&b'.') {
            end += 1;
            end += bytes[end..]
                .iter()
                .take_while(|byte| byte.is_ascii_digit())
                .count();
        }
        if matches!(bytes.get(end), Some(b'e' | b'E')) {
            end += 1;
            if matches!(bytes.get(end), Some(b'+' | b'-')) {
                end += 1;
            }
            end += bytes[end..]
                .iter()
                .take_while(|byte| byte.is_ascii_digit())
                .count();
        }
        let (token, rest) = self.0.split_at(end);
        let value = finite(token.parse().map_err(|_| Error::Syntax)?)?;
        self.0 = rest;
        Ok(value)
    }
}

fn display(value: f64) -> String {
    if value == 0.0 {
        return "0".into();
    }
    // 保留 15 位有效數字。先從同一次進位的科學記號取得小數位數。
    let scientific = format!("{value:.14e}");
    // 極接近浮點數上限時，進位可能讓結果在續算時溢位。
    if scientific.parse::<f64>().is_ok_and(f64::is_infinite) {
        return format!("{value:e}");
    }
    let (significand, exponent) = scientific.split_once('e').expect("科學記號");
    let exponent: i32 = exponent.parse().expect("科學記號指數");
    if (-6..=14).contains(&exponent) {
        let decimal = format!("{value:.width$}", width = (14 - exponent) as usize);
        return if decimal.contains('.') {
            decimal.trim_end_matches('0').trim_end_matches('.').into()
        } else {
            decimal
        };
    }
    format!(
        "{}e{exponent}",
        significand.trim_end_matches('0').trim_end_matches('.')
    )
}

fn normalize(expression: &str) -> std::result::Result<String, Error> {
    if expression.len() > MAX_BYTES {
        return Err(Error::Limit);
    }
    Ok(expression
        .replace('−', "-")
        .replace('×', "*")
        .replace('÷', "/"))
}

pub fn evaluate(expression: &str) -> std::result::Result<Calculation, Error> {
    let normalized = normalize(expression)?;
    let mut parser = Parser(&normalized);
    let value = parser.sum(0)?;
    if !parser.0.trim().is_empty() {
        return Err(Error::Syntax);
    }
    Ok(Calculation {
        result: display(value),
        value,
    })
}

pub fn cli(args: &[String]) -> Result<()> {
    if let [first, rest @ ..] = args
        && first == "--programmer"
    {
        return programmer::cli(rest);
    }
    if let [flag, a, unit_a, b, unit_b, rest @ ..] = args
        && flag == "--transfer" && rest.len() <= 1
    {
        let percent = rest.first().map_or("100", String::as_str);
        println!("{}", transfer::estimate(a, unit_a, b, unit_b, percent)?);
        return Ok(());
    }
    if let [flag, value, from] = args && flag == "--all-units" {
        println!("{}", convert_all(value, from)?);
        return Ok(());
    }
    let mut args = args.iter().map(String::as_str);
    let mut mode = args.next();
    if matches!(mode, Some("--help" | "-h")) && args.next().is_none() {
        println!("{USAGE}");
        return Ok(());
    }
    let (ui, json) = (mode == Some("--ui"), mode == Some("--json"));
    if ui || json {
        mode = args.next();
    }
    let expression = if mode == Some("--") {
        args.next()
    } else {
        mode
    };
    let Some(expression) = expression.filter(|_| args.next().is_none()) else {
        bail!("{USAGE}")
    };
    let calculated = evaluate(expression);
    if ui {
        match calculated {
            Ok(value) => println!("R\t{}", value.result),
            Err(error) => println!("E\t{}", error.code()),
        }
    } else {
        let calculated = calculated?;
        if json {
            println!("{}", serde_json::to_string(&calculated)?);
        } else {
            println!("{}", calculated.result);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn converts_units_in_expressions() {
        for (input, expected) in [
            ("convert(5,L/100km,km/L)", "20"),
            ("convert(20,km/L,L/100km)", "5"),
            ("convert(3.785411784,mpgUS,km/L)", "1.609344"),
            ("convert(4.54609,mpgUK,km/L)", "1.609344"),
            ("convert(200,Wh/km,kWh/100km)", "20"),
            ("convert(200,Wh/km,km/kWh)", "5"),
            ("convert(0,mi/kWh,km/kWh)", "0"),
            ("convert(68,F,C)", "20"),
            ("convert(-40,C,F)", "-40"),
            ("convert(0,C,K)", "273.15"),
            ("convert(1+2, GiB, MiB)/2", "1536"),
            ("convert(1,GB,MB)", "1000"),
            ("convert(1,lb,oz)", "16"),
            ("convert(2,cup180,mL)", "360"),
            ("convert(1,cupUS,flozUS)", "8"),
            ("convert(3,tsp5,tbsp15)", "1"),
            ("convert(1,galUS,mL)", "3785.411784"),
            ("convert(1,ha,m2)", "10000"),
            ("convert(36,kmh,mps)", "10"),
            ("convert(1000,Mbps,MB/s)", "125"),
            ("convert(8,MiB/s,Mbps)", "67.108864"),
            ("convert(2.4,GHz,MHz)", "2400"),
            ("convert(1250,W,kW)", "1.25"),
            ("convert(1,kWh,MJ)", "3.6"),
            ("convert(1,atm,hPa)", "1013.25"),
            ("convert(convert(2,mi,km),km,mi)", "2"),
            ("convert(1.5,h,min)", "90"),
        ] {
            assert_eq!(evaluate(input).unwrap().result, expected, "{input}");
        }
        for bad in [
            "convert(1,km/L,km/kWh)",
            "convert(-1,mpgUS,mpgUK)",
            "convert(0,Wh/km,km/kWh)",
            "convert(1,m,s)",
            "convert(1,W,Wh)",
            "convert(1,MB,MB/s)",
            "convert(1,mbps,MB/s)",
            "convert(1,,m)",
            "convert(1,gb,MB)",
            "convert(1,kg)",
            "convert(1e308,km,mm)",
            "convert(1,m,m,s)",
        ] {
            assert!(evaluate(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn evaluates_arithmetic_with_standard_precedence() -> Result<()> {
        for (input, expected) in [
            ("2+3×4", "14"),
            ("(2+3)×4", "20"),
            ("−2^2", "-4"),
            ("2^-3", "0.125"),
            ("2^3^2", "512"),
            ("0.1+0.2", "0.3"),
            ("√(9)+sqrt(16)", "7"),
            ("200*7.5%", "15"),
            (".5+3e−2", "0.53"),
            ("π÷pi", "1"),
            ("1/-1e−7", "-10000000"),
            ("-0", "0"),
            ("1e-9", "1e-9"),
            ("1e20", "1e20"),
        ] {
            assert_eq!(evaluate(input)?.result, expected, "{input}");
        }
        let largest = evaluate("1.7976931348623157e308")?;
        assert_eq!(evaluate(&largest.result)?.value, f64::MAX);
        Ok(())
    }

    #[test]
    fn scientific_functions_share_explicit_angle_units() -> Result<()> {
        for (expression, expected) in [
            ("sin(pi/2)", "1"),
            ("cos(pi)", "-1"),
            ("tan(pi/4)", "1"),
            ("sind(-390)", "-0.5"),
            ("cosd(450)", "0"),
            ("tand(540)", "0"),
            ("asind(0.5)+acosd(0)+atand(1)", "165"),
            ("asin(1)+acos(0)-4*atan(1)", "0"),
            ("log(1000)+log2(8)+ln(exp(2))", "8"),
            ("sqrt(1-sind(30)^2)^2", "0.75"),
            ("convert(10*cosd(60),m,cm)", "500"),
        ] {
            assert_eq!(evaluate(expression)?.result, expected, "{expression}");
        }
        assert!(evaluate("sind(1e-10)")?.value > 0.0);
        for invalid in [
            "tan(pi/2)",
            "tan(5*pi/2)",
            "tand(-270)",
            "acos(2)",
            "asind(-2)",
            "ln(0)",
            "log(-1)",
            "log2(0)",
        ] {
            assert_eq!(evaluate(invalid).err(), Some(Error::Domain), "{invalid}");
        }
        assert_eq!(evaluate("exp(1000)").err(), Some(Error::Range));
        assert_eq!(evaluate("sindd(1)").err(), Some(Error::Syntax));
        assert_eq!(
            evaluate(&format!("{}0{}", "sin(".repeat(40), ")".repeat(40))).err(),
            Some(Error::Limit)
        );
        Ok(())
    }

    #[test]
    fn rejects_invalid_unbounded_or_nonfinite_expressions() {
        for (input, error) in [
            ("1/0", Error::DivisionByZero),
            ("0^-1", Error::DivisionByZero),
            ("sqrt(-1)", Error::Domain),
            ("(-2)^.5", Error::Domain),
            ("1e308*10", Error::Range),
            ("1e900", Error::Range),
            ("1e+", Error::Syntax),
            ("sqrt 9", Error::Syntax),
            ("1+2abc", Error::Syntax),
            ("..2", Error::Syntax),
            ("2 3", Error::Syntax),
            ("", Error::Syntax),
        ] {
            assert_eq!(evaluate(input).err(), Some(error), "{input}");
        }
        assert_eq!(evaluate(&"-".repeat(512)).err(), Some(Error::Limit));
        assert_eq!(evaluate(&"9".repeat(513)).err(), Some(Error::Limit));
    }
}
