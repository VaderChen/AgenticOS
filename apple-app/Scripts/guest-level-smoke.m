// 直接測試客體送往 AudioQueue 的相同音量處理，不開啟音訊裝置。
#import "../Native/GuestAudio.m"
#include <assert.h>
#include <stdio.h>
int main(void) {
    GuestAudio audio={.frame_bytes=4,.output_gain=1.5f,.recovery_frames=9600};
    int16_t quiet[]={0,0,4000,-2000};
    level_output(&audio,quiet,2);
    assert(quiet[0]==0 && quiet[1]==0 && quiet[2]==6000 && quiet[3]==-3000);
    int16_t loud[]={INT16_MIN,16384,INT16_MAX,-16384};
    level_output(&audio,loud,2);
    assert(loud[0]==-31784 && loud[1]==15892 && loud[2]>31780 && loud[3]==-15892);
    for(int i=0;i<150;i++){
        int16_t samples[512]={0};
        samples[0]=10000; samples[1]=-5000;
        level_output(&audio,samples,256);
        assert(samples[0]>=9699 && samples[0]<=15000 && abs(samples[0]+2*samples[1])<=1);
    }
    assert(audio.output_gain>1.48f);
    puts("客體一般訊號、靜音、雙聲道峰值及平滑恢復通過");
}
