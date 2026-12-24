//! 硬體、音訊、語音與智慧家庭裝置。
#[cfg(target_os = "linux")]
pub mod audio_devices;
pub mod hardware;
pub mod matter;
pub mod spatial_audio;
pub mod voice;
