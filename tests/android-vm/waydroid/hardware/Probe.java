package os.agentic.hwprobe;

import android.app.Activity;
import android.media.*;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.util.Log;
import android.view.*;
import android.widget.LinearLayout;
import java.nio.*;
import static android.opengl.GLES30.*;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class Probe extends Activity implements GLSurfaceView.Renderer, SurfaceHolder.Callback {
    static final String TAG = "AOSProbe";
    static final boolean ES3=true;
    static final boolean VIDEO=true;
    int w, h, framesDrawn;
    GLSurfaceView view;
    final ByteBuffer color=ByteBuffer.allocateDirect(4);
    final ByteBuffer order=ByteBuffer.allocateDirect(3).put(new byte[]{0,1,2});
    public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        view = new GLSurfaceView(this);
        view.setEGLContextClientVersion(ES3?3:2);
        view.setRenderer(this);
        view.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);
        root.addView(view, new LinearLayout.LayoutParams(-1,0,1));
        if (VIDEO) {
            SurfaceView video = new SurfaceView(this);
            video.getHolder().addCallback(this);
            root.addView(video, new LinearLayout.LayoutParams(-1,0,1));
        }
        setContentView(root);
    }
    int shader(int type, String code) {
        int id = glCreateShader(type);
        glShaderSource(id, code);
        glCompileShader(id);
        int[] ok = new int[1];
        glGetShaderiv(id, GL_COMPILE_STATUS, ok, 0);
        if (ok[0]==0) throw new IllegalStateException(glGetShaderInfoLog(id));
        return id;
    }
    public void onSurfaceCreated(GL10 gl,EGLConfig config) {
        Log.i(TAG,"renderer="+glGetString(GL_RENDERER));
        Log.i(TAG,"version="+glGetString(GL_VERSION));
        int program = glCreateProgram();
        glAttachShader(program,shader(GL_VERTEX_SHADER,ES3?
            "#version 300 es\nin vec2 p;void main(){gl_Position=vec4(p+float(gl_InstanceID),0.,1.);}" :
            "attribute vec2 p;void main(){gl_Position=vec4(p,0.,1.);}"));
        glAttachShader(program,shader(GL_FRAGMENT_SHADER,ES3?
            "#version 300 es\nprecision mediump float;uniform sampler2D s;out vec4 c;void main(){c=texelFetch(s,ivec2(0),0);}" :
            "precision mediump float;uniform sampler2D s;void main(){gl_FragColor=texture2D(s,vec2(.5));}"));
        glBindAttribLocation(program,0,"p");
        glLinkProgram(program);
        glUseProgram(program);
        FloatBuffer coords=ByteBuffer.allocateDirect(24).order(ByteOrder.nativeOrder()).asFloatBuffer();
        coords.put(new float[]{-.8f,-.8f, .8f,-.8f, 0,.8f}).position(0);
        int[] buffers=new int[1];
        if(ES3) {
            glGenVertexArrays(1,buffers,0);
            glBindVertexArray(buffers[0]);
            glGenBuffers(1,buffers,0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffers[0]);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER,3,null,GL_STATIC_DRAW);
            ByteBuffer map=(ByteBuffer)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER,0,3,GL_MAP_WRITE_BIT|GL_MAP_INVALIDATE_BUFFER_BIT);
            map.put(new byte[]{0,1,2});
            if(!glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER)) throw new IllegalStateException("unmap");
        }
        glGenBuffers(1,buffers,0);
        glBindBuffer(GL_ARRAY_BUFFER,buffers[0]);
        glBufferData(GL_ARRAY_BUFFER,24,coords,GL_STATIC_DRAW);
        glVertexAttribPointer(0,2,GL_FLOAT,false,0,0);
        glEnableVertexAttribArray(0);
        glGenTextures(1,buffers,0);
        glBindTexture(GL_TEXTURE_2D,buffers[0]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if(ES3) glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,1,1);
        glUniform1i(glGetUniformLocation(program,"s"),0);
        framesDrawn=0;
    }
    public void onSurfaceChanged(GL10 gl,int width,int height) {
        w=width; h=height; glViewport(0,0,w,h);
    }
    public void onDrawFrame(GL10 gl) {
        glClearColor(0,0.25f,0.5f,1);
        glClear(GL_COLOR_BUFFER_BIT);
        float t=Math.min(framesDrawn/7f,1f);
        color.clear();
        color.put((byte)(255*t)).put((byte)128).put((byte)(255*(1f-t))).put((byte)255).flip();
        if(ES3) glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,color);
        else glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,color);
        order.position(0);
        if(ES3) {
            glDrawElementsInstanced(GL_TRIANGLES,3,GL_UNSIGNED_BYTE,0,1);
            long fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
            int wait=glClientWaitSync(fence,GL_SYNC_FLUSH_COMMANDS_BIT,1000000000L);
            if(wait!=GL_CONDITION_SATISFIED && wait!=GL_ALREADY_SIGNALED) throw new IllegalStateException("fence");
            glDeleteSync(fence);
        } else if((framesDrawn&1)==0) glDrawArrays(GL_TRIANGLES,0,3);
        else glDrawElements(GL_TRIANGLES,3,GL_UNSIGNED_BYTE,order);
        ByteBuffer px=ByteBuffer.allocateDirect(4);
        glReadPixels(w/2,h/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
        Log.i(TAG,"pixel="+(px.get(0)&255)+","+(px.get(1)&255)+","+(px.get(2)&255)+" error="+glGetError());
        if(++framesDrawn<8) view.requestRender();
    }
    public void surfaceCreated(SurfaceHolder holder) {
        new Thread(() -> {
            for(String name : new String[]{"avc","hevc"}) {
                try {play(holder.getSurface(), name);}
                catch(Exception e) {Log.e(TAG,"decode "+e);}
            }
        }).start();
    }
    public void surfaceChanged(SurfaceHolder holder,int format,int w,int h) {}
    public void surfaceDestroyed(SurfaceHolder holder) {}
    void play(Surface surface, String name) throws Exception {
        MediaExtractor extractor = new MediaExtractor();
        MediaCodec codec = null;
        try (android.content.res.AssetFileDescriptor fd=getAssets().openFd(name+".mp4")) {
            extractor.setDataSource(fd);
            extractor.selectTrack(0);
            MediaFormat format=extractor.getTrackFormat(0);
            codec=MediaCodec.createDecoderByType(format.getString(MediaFormat.KEY_MIME));
            codec.configure(format,surface,null,0);
            codec.start();
            MediaCodec.BufferInfo info=new MediaCodec.BufferInfo();
            boolean eos=false;
            int frames=0;
            long previous=Long.MIN_VALUE;
            long begin=System.nanoTime();
            long end=begin+5000000000L;
            while(System.nanoTime()<end) {
                int i=eos?-1:codec.dequeueInputBuffer(2000);
                if(i>=0) {
                    int n=extractor.readSampleData(codec.getInputBuffer(i),0);
                    eos=n<0;
                    codec.queueInputBuffer(i,0,Math.max(n,0),eos?0:extractor.getSampleTime(),eos?MediaCodec.BUFFER_FLAG_END_OF_STREAM:0);
                    if(!eos) extractor.advance();
                }
                int j=codec.dequeueOutputBuffer(info,6000);
                if(j>=0) {
                    if(info.size>0) {
                        if (info.presentationTimeUs <= previous) throw new IllegalStateException("PTS");
                        previous=info.presentationTimeUs;
                        frames++;
                        long wait=(begin+info.presentationTimeUs*1000-System.nanoTime())/1000000;
                        if(wait>0) Thread.sleep(wait);
                    }
                    codec.releaseOutputBuffer(j,info.size>0);
                    if((info.flags&MediaCodec.BUFFER_FLAG_END_OF_STREAM)!=0) break;
                }
            }
            Log.i(TAG,"codec="+codec.getName()+" frames="+frames);
        } finally {
            if(codec!=null) codec.release();
            extractor.release();
        }
    }
}
