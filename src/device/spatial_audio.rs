pub use agenticos_spatial_dsp::*;

mod command;
pub use command::run;
pub(crate) use command::elevation_setting;

// 介面由高到低排列，濾波器檔案仍沿用原來的索引順序。
pub(crate) const HEIGHT_LEVELS: [(&str, i16); 5] =
    [("高", 20), ("稍高", 10), ("標準", 0), ("稍低", -10), ("低", -20)];
