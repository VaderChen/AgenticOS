#define _POSIX_C_SOURCE 200809L
#include "onnxruntime_c_api.h"
#include <pthread.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* P10 與一般 Linux 共用同一段 PCM。每個語句只合成一次，播放與下一句推論可同時進行。 */
enum { MIX_RATE = 24000, OUT_RATE = 48000 };
typedef struct {
    int16_t *data;
    size_t count, capacity;
} Pcm;

static int16_t *reserve(Pcm *pcm, size_t extra) {
    /* RIFF 與 WAVE 的資料長度欄位為 32 位元。 */
    const size_t limit = (UINT32_MAX - 44) / 8;
    if (extra > limit - pcm->count)
        return NULL;
    size_t needed = pcm->count + extra;
    if (needed > pcm->capacity) {
        size_t cap = needed + needed / 4 + 256;
        int16_t *data = realloc(pcm->data, cap * sizeof(*data));
        if (!data)
            return NULL;
        pcm->data = data;
        pcm->capacity = cap;
    }
    int16_t *start = pcm->data + pcm->count;
    pcm->count = needed;
    return start;
}

static int quiet(Pcm *pcm, unsigned ms) {
    size_t n = ms * (MIX_RATE / 1000);
    int16_t *p = reserve(pcm, n);
    if (!p)
        return 0;
    memset(p, 0, n * sizeof(*p));
    return 1;
}

static int append_audio(Pcm *pcm, const float *samples, size_t n, int rate, float gain) {
    if (!n || rate <= 0)
        return 0;
    float peak = 0;
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(samples[i]))
            return 0;
        peak = fmaxf(peak, fabsf(samples[i]));
    }
    if (peak > 0)
        gain = fminf(gain, 0.90f / peak);
    size_t count = (uint64_t)n * MIX_RATE / (unsigned)rate;
    int16_t *dst = reserve(pcm, count);
    if (!dst)
        return 0;
    for (size_t i = 0; i < count; ++i) {
        uint64_t pos = (uint64_t)i * (unsigned)rate;
        size_t left = pos / MIX_RATE, right = left + 1 < n ? left + 1 : left;
        float frac = (float)(pos % MIX_RATE) / MIX_RATE;
        dst[i] = (int16_t)lrintf((samples[left] + frac * (samples[right] - samples[left])) * gain *
                                 32767);
    }
    return 1;
}

static void le32(uint8_t *p, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8 * i));
}
static int wave_header(const Pcm *all) {
    uint8_t head[44] = "RIFF    WAVEfmt ";
    memcpy(head + 36, "data", 4);
    le32(head + 4, (uint32_t)(36 + all->count * 8));
    le32(head + 16, 16);
    head[20] = 1;
    head[22] = 2;
    le32(head + 24, OUT_RATE);
    le32(head + 28, OUT_RATE * 4);
    head[32] = 4;
    head[34] = 16;
    le32(head + 40, (uint32_t)(all->count * 8));
    if (fwrite(head, 1, sizeof(head), stdout) != sizeof(head))
        return 0;
    return 1;
}
static int write_pcm(FILE *sink,const Pcm *all) {
    int16_t out[4096];
    for (size_t i = 0; i < all->count;) {
        size_t n = all->count - i;
        if (n > 1024)
            n = 1024;
        for (size_t j = 0; j < n; ++j) {
            int a = all->data[i + j];
            int b = i + j + 1 < all->count ? all->data[i + j + 1] : a;
            out[j * 4] = out[j * 4 + 1] = (int16_t)a;
            out[j * 4 + 2] = out[j * 4 + 3] = (int16_t)((a + b) / 2);
        }
        if (fwrite(out, sizeof(*out), n * 4, sink) != n * 4)
            return 0;
        i += n;
    }
    return fflush(sink) == 0;
}

typedef struct {
    FILE *sink;
    Pcm pcm;
    pthread_t thread;
    int active, ok;
} Playback;
static void *write_clause(void *arg) {
    Playback *play=arg;
    play->ok=write_pcm(play->sink,&play->pcm);
    return NULL;
}
static int drain(Playback *play) {
    if (!play->active) return 1;
    pthread_join(play->thread,NULL);
    play->active=0;
    return play->ok;
}
static int enqueue(Playback *play,Pcm *next) {
    if (!drain(play)) return 0;
    if (!play->sink && !(play->sink=popen("./play --pcm","w"))) return 0;
    Pcm reuse=play->pcm;
    play->pcm=*next;
    *next=reuse;
    next->count=0;
    play->active=pthread_create(&play->thread,NULL,write_clause,play)==0;
    return play->active;
}

/* ONNX 模型的文字、聲調和語言輸入都在相鄰音素間插入空白編號。 */
static const OrtApi *ort;
static int checked(OrtStatus *status) {
    if (!status) return 1;
    fprintf(stderr, "%s\n", ort->GetErrorMessage(status));
    ort->ReleaseStatus(status);
    return 0;
}
static int synthesize(OrtSession *session, OrtMemoryInfo *mem, char *line, float scale, Pcm *pcm) {
    enum { MAX_T = 1025 };
    int64_t inputs[3][MAX_T] = {{0}}, count = 1, speaker = 0;
    char *save = NULL;
    for (char *tok = strtok_r(line, " \t\r\n", &save); tok; tok = strtok_r(NULL, " \t\r\n", &save)) {
        unsigned p,t,l;
        if (sscanf(tok,"%u:%u:%u",&p,&t,&l)!=3 || p>=88 || t>5 || l>1 || count+2>MAX_T) return 0;
        inputs[0][count]=p; inputs[1][count]=t; inputs[2][count]=l;
        count+=2;
    }
    if (count==1) return 1;
    float noise=0.667f;
    int64_t dims[]={1,count}, one=1;
    const char *names[]={"x","tone","lang","x_lengths","sid","noise_scale","length_scale"};
    const char *wav="wav";
    void *buffers[]={inputs[0],inputs[1],inputs[2],&count,&speaker,&noise,&scale};
    OrtValue *values[7]={0}, *output=NULL;
    OrtTensorTypeAndShapeInfo *shape=NULL;
    int ok=0;
    for (int i=0; i<7; i++) {
        size_t bytes=i<3 ? (size_t)count*sizeof(int64_t) : i<5 ? sizeof(int64_t) : sizeof(float);
        if (!checked(ort->CreateTensorWithDataAsOrtValue(mem,buffers[i],bytes,
                i<3?dims:&one,i<3?2:1,i<5?ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                &values[i]))) goto done;
    }
    size_t length=0;
    float *data=NULL;
    if (checked(ort->Run(session,NULL,names,(const OrtValue *const *)values,7,&wav,1,&output)) &&
        checked(ort->GetTensorTypeAndShape(output,&shape)) &&
        checked(ort->GetTensorShapeElementCount(shape,&length)) &&
        checked(ort->GetTensorMutableData(output,(void **)&data)))
        ok=append_audio(pcm,data,length,16000,1.7f);
done:
    if (shape) ort->ReleaseTensorTypeAndShapeInfo(shape);
    if (output) ort->ReleaseValue(output);
    for(int i=0;i<7;i++) if(values[i]) ort->ReleaseValue(values[i]);
    return ok;
}
int main(int argc,char **argv) {
    int stream=argc==3 && !strcmp(argv[2],"--stream");
    int optimize=argc==3 && !strcmp(argv[2],"--optimize");
    if((argc!=2 && !stream && !optimize) || chdir(argv[1])) return 2;
    ort=OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!ort) return 2;
    OrtEnv *env=NULL;
    OrtSessionOptions *opt=NULL;
    OrtSession *session=NULL;
    OrtMemoryInfo *mem=NULL;
    char *line=NULL;
    size_t capacity=0;
    Pcm pcm={0};
    int ok=0;
    Playback play={0};
    long cores=sysconf(_SC_NPROCESSORS_ONLN);
    int threads=(int)(cores>8?8:(cores>1?cores:1));
    if (!checked(ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING,"AgenticOS",&env)) ||
        !checked(ort->CreateSessionOptions(&opt)) ||
        !checked(ort->SetIntraOpNumThreads(opt,threads)) ||
        !checked(ort->SetSessionGraphOptimizationLevel(opt,ORT_ENABLE_EXTENDED)) ||
        (optimize && !checked(ort->SetOptimizedModelFilePath(opt,"mandarin/prime.ort"))) ||
        !checked(ort->CreateSession(env,optimize ? "mandarin/prime.onnx" : "mandarin/prime.ort",opt,&session)) ||
        !checked(ort->CreateCpuMemoryInfo(OrtArenaAllocator,OrtMemTypeDefault,&mem))) goto done;
    if(optimize){ok=1; goto done;}
    const char *setting=getenv("AGENTICOS_SPEECH_RATE");
    int percent=setting ? atoi(setting) : 100;
    if(percent<50 || percent>150) percent=100;
    if(!quiet(&pcm,90)) goto done;
    size_t initial=pcm.count;
    int voiced=0;
    while(getline(&line,&capacity,stdin)>0) {
        size_t before=pcm.count;
        if(!synthesize(session,mem,line,100.0f/percent,&pcm)) goto done;
        if (pcm.count==before) continue;
        voiced=1;
        if(stream && !enqueue(&play,&pcm)) goto done;
    }
    if(!ferror(stdin) && voiced && quiet(&pcm,170)) {
        if(stream) ok=drain(&play) && write_pcm(play.sink,&pcm);
        else ok=pcm.count>initial && wave_header(&pcm) && write_pcm(stdout,&pcm);
    }
done:
    drain(&play);
    if(play.sink && pclose(play.sink)!=0) ok=0;
    free(play.pcm.data); free(line); free(pcm.data);
    if(mem) ort->ReleaseMemoryInfo(mem);
    if(session) ort->ReleaseSession(session);
    if(opt) ort->ReleaseSessionOptions(opt);
    if(env) ort->ReleaseEnv(env);
    return ok ? 0 : 4;
}
