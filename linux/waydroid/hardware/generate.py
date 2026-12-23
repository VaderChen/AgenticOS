"""從 NDK GLES 2/3 原型同步產生兩端型別、資料長度檢查與分派表。"""
from pathlib import Path
import re
import sys

include, output = map(Path, sys.argv[1:])
header = (include/'GLES3/gl3.h').read_text()
funcs = re.findall(r'^GL_APICALL (.+?)GL_APIENTRY (gl\w+) \((.+?)\);',header,re.M)
if len(funcs)!=246:
    raise ValueError('請檢查 NDK 的 GLES 3.0 原型')
client, server, lookup = [], [], []
for opcode,(ret,name,signature) in enumerate(funcs,16):
    ret=ret.strip()
    args=[] if signature=='void' else [re.fullmatch(r'(.+?)(\w+)',p.strip()).groups() for p in signature.split(',')]
    names=[var for _,var in args]
    decl='extern "C" '+ret+' '+name+'('+signature+')'
    lookup.append(f'if(!strcmp(symbol,"{name}")) return (void*){name};')
    client += [decl+' {',f'    if (!active) return local<decltype(&{name})>("{name}")('+','.join(names)+');']
    scalars=[]
    host=[]
    pointers=[]
    for index,(typ,var) in enumerate(args):
        typ=typ.strip()
        if '*' in typ:
            pointers.append((typ,var))
            scalars.append('0')
        else:
            scalar=f'q.args[{index}]'
            if typ=='GLsync':
                host.append(f'GLsync sync=fence({scalar});')
                scalars.append('uint32_t(uintptr_t(sync))')
                continue
            if typ=='GLuint64':
                scalar=f'((uint64_t(q.args[{index+1}])<<32)|{scalar})'
                scalars.extend([f'uint32_t({var})',f'uint32_t({var}>>32)'])
            elif typ=='GLfloat':
                scalar=f'asFloat({scalar})'
                scalars.append(f'bits({var})')
            else:
                scalars.append(f'uint32_t({var})')
            host.append(f'{typ} {var}=({typ}){scalar};')
    before=[]
    after=[]
    incoming='nullptr'
    size='0'
    out='nullptr'
    outsize='0'
    expr=f'fn({",".join(names)})'
    sync=ret!='void' or name in ('glFinish','glFlush')
    if name=='glGetString':
        client+=['    return active->string(name);','}']
        continue
    # 客體不接收主機指標。對映資料與同步物件以客體記憶體和工作階段代號表示。
    if name=='glGetStringi':
        client+=['    return active->extension(name,index);','}']
        continue
    if name in ('glUnmapBuffer','glGetBufferPointerv','glFlushMappedBufferRange'):
        action={'glUnmapBuffer':'return active->unmap(target)',
                'glGetBufferPointerv':'active->pointer(target,pname,params)',
                'glFlushMappedBufferRange':'active->writeMap(target,offset,length)'}[name]
        client+=['    '+action+';','}']
        continue
    if name=='glMapBufferRange':
        client+=[f'    return active->map({opcode},target,offset,length,access);','}']
        host+=['if(!bindingFor(target) || length<=0 || length>MAX_GL || !bound(bindingFor(target)))return false;',
               'auto p=fn(target,offset,length,access);',
               'if(p){if(access&GL_MAP_READ_BIT)result.assign((uint8_t*)p,(uint8_t*)p+length); reply.value=API(glUnmapBuffer)(target);}']
        server+=[f'case {opcode}: {{', f'    static auto fn=API({name});']+host+['break;}']
        continue
    if name=='glFenceSync':
        expr='saveFence('+expr+')'
    if name=='glDeleteSync':
        expr+='; fences.erase(q.args[0])'
    if name=='glGetIntegerv':
        before+=['if(pname==GL_NUM_EXTENSIONS && active->version==3){*data=4;return;}',
                 'if(pname==GL_NUM_PROGRAM_BINARY_FORMATS || pname==GL_NUM_SHADER_BINARY_FORMATS){*data=0;return;}',
                 'if(pname==GL_PROGRAM_BINARY_FORMATS || pname==GL_SHADER_BINARY_FORMATS)return;']
    if name=='glGetProgramiv':
        before+=['if(pname==GL_PROGRAM_BINARY_LENGTH){*params=0;return;}']
    if name=='glGetProgramBinary':
        client+=['    if(length)*length=0;','}']
        continue
    if name=='glShaderSource':
        before+=['std::vector<char> source;', 'if(count<0 || count>65536 || !string) return invalid();',
                 'for(int i=0;i<count;i++){if(!string[i])return invalid(); size_t n=length && length[i]>=0?length[i]:strlen(string[i]); if(n>MAX_GL-source.size())return invalid();source.insert(source.end(),string[i],string[i]+n);}']
        incoming,size='source.data()','source.size()'
        host+=['const char* src=(const char*)input.data(); GLint len=q.bytes;']
        expr='fn(shader,1,&src,&len)'
    elif name in ['glGetActiveAttrib','glGetActiveUniform','glGetAttachedShaders','glGetShaderPrecisionFormat',
                  'glGetProgramInfoLog','glGetShaderInfoLog','glGetShaderSource','glGetTransformFeedbackVarying','glGetActiveUniformBlockName','glGetSynciv']:
        sync=True
        n='bufSize'
        if name=='glGetSynciv': n='size_t(bufSize)*4'
        if name=='glGetShaderPrecisionFormat': n='0'
        if name=='glGetAttachedShaders': n='maxCount*size_t(4)'
        before+=[f'size_t len=({n});if(len>MAX_GL-16)return invalid();std::vector<uint8_t> buf(len+16);']
        host+=[f'size_t len=({n});if(len>MAX_GL-16)return false;result.resize(len+16);']
        for i,(typ,var) in enumerate(pointers):
            off=16 if var in ['infoLog','name','source','shaders','uniformBlockName','values'] else i*8 if name=='glGetShaderPrecisionFormat' else i*4
            copy='len' if off==16 else '8' if var=='range' else '4'
            host+=[f'{typ} {var}=({typ})(result.data()+{off});']
            after+=[f'if({var})memcpy({var},buf.data()+{off},{copy});']
        out,outsize='buf.data()','buf.size()'
    elif name in ('glGetUniformIndices','glTransformFeedbackVaryings'):
        count,strings=names[1:3]
        before+=[f'if({count}<0 || {count}>65536)return invalid();std::vector<char> strings;',
                 f'for(int i=0;i<{count};i++){{if(!{strings}||!{strings}[i])return invalid();size_t n=strlen({strings}[i])+1;if(n>MAX_GL-strings.size())return invalid();strings.insert(strings.end(),{strings}[i],{strings}[i]+n);}}']
        incoming,size='strings.data()','strings.size()'
        host+=[f'if({count}<0 || {count}>65536)return false;std::vector<const char*> list;size_t pos=0;',
               f'for(int i=0;i<{count};i++){{if(pos>=q.bytes)return false;auto s=(const char*)input.data()+pos;auto end=(const char*)memchr(s,0,q.bytes-pos);if(!end)return false;list.push_back(s);pos+=1+(end-s);}}',
               f'auto {strings}=list.data();']
        if name=='glGetUniformIndices':
            sync=True
            out,outsize='uniformIndices','size_t(uniformCount)*4'
            host+=['result.resize(uniformCount*4);auto uniformIndices=(GLuint*)result.data();']
    elif name=='glGetActiveUniformsiv':
        sync=True
        incoming,out='uniformIndices','params'
        size=outsize='size_t(uniformCount)*4'
        host+=['if(size_t(uniformCount)*4!=q.bytes)return false;result.resize(q.bytes);',
               'auto uniformIndices=(const GLuint*)input.data();auto params=(GLint*)result.data();']
    elif name in ('glShaderBinary','glProgramBinary'):
        client+=['    return invalid();','}']
        continue
    elif name=='glGetVertexAttribPointerv':
        client+=['    if(pointer && index<16) *pointer=(void*)active->arrays[index].ptr; else invalid();','}']
        continue
    elif name in ('glVertexAttribPointer','glVertexAttribIPointer','glDrawElements','glDrawRangeElements','glDrawElementsInstanced'):
        typ,var=pointers[0]
        if name=='glVertexAttribIPointer':
            before+=['if(index>=16||!active->arrayBuffer)return invalid();',
                     'active->arrays[index]={pointer,size,type,GL_FALSE,stride,active->arrayBuffer};']
            binding='GL_ARRAY_BUFFER_BINDING'
        elif name=='glVertexAttribPointer':
            before+=['if(index>=16)return invalid();','active->arrays[index]={pointer,size,type,normalized,stride,active->arrayBuffer};',
                     'if(!active->arrayBuffer)return;']
            binding='GL_ARRAY_BUFFER_BINDING'
        else:
            if name=='glDrawElements':
                before+=['if(!active->elementBuffer) return active->indices(mode,count,type,indices);',
                         'if(!active->prepareElements(count,type,uintptr_t(indices)))return invalid();']
            else:
                before+=['if(!active->elementBuffer)return invalid();']
            binding='GL_ELEMENT_ARRAY_BUFFER_BINDING'
        before+= [f'if((uintptr_t){var}>INT32_MAX)return invalid();']
        slot=names.index(var)
        scalars[slot]=f'uint32_t((uintptr_t){var})'
        host+=[f'if(!bound({binding}) || q.args[{slot}]>INT32_MAX) return false;',
               f'const void *{var}=(const void*)(uintptr_t)q.args[{slot}];']
    elif name in ('glTexImage2D','glTexSubImage2D','glTexImage3D','glTexSubImage3D','glReadPixels') or name.startswith('glCompressed'):
        typ,var=pointers[0]
        slot=names.index(var)
        read=name=='glReadPixels'
        layout,buffer,token=('pack','packBuffer','GL_PIXEL_PACK_BUFFER_BINDING') if read else ('unpack','unpackBuffer','GL_PIXEL_UNPACK_BUFFER_BINDING')
        amount='size_t(imageSize)' if 'Compressed' in name else layout+'.bytes(width,height,format,type'+(',depth' if '3D' in name else '')+')'
        nullable=name in ('glTexImage2D','glTexImage3D')
        before+=[f'bool pbo=active->{buffer}!=0;',
                 f'if(pbo && uintptr_t({var})>INT32_MAX)return invalid();',
                 'size_t amount=pbo?0:'+amount.replace(layout+'.','active->'+layout+'.')+';']
        scalars[slot]=f'pbo?uint32_t(uintptr_t({var})):0'
        scalars+=['uint32_t(pbo)']
        host+=[f'bool pbo=es3 && bound({token});',
               f'if(pbo!=bool(q.args[{len(names)}]) || q.args[{slot}]>INT32_MAX)return false;',
               f'size_t amount=pbo?0:{amount};if(amount>MAX_GL)return false;']
        if read:
            sync=True
            out,outsize=var,'amount'
            host+=['result.resize(amount);']
            ptr='result.data()'
        else:
            incoming,size=var,'amount'
            if nullable:size=f'{var}?amount:0'
            host+=['if(q.bytes!=amount'+(' && q.bytes' if nullable else '')+')return false;']
            ptr='(q.bytes?input.data():nullptr)'
        host+=[f'{typ} {var}=pbo?({typ})uintptr_t(q.args[{slot}]):{ptr};']
    elif pointers:
        assert len(pointers)==1,name
        typ,var=pointers[0]
        nullable=name=='glBufferData'
        mode='in'
        if var in ('name','uniformBlockName'):
            incoming,size=var,f'strlen({var})+1'
            host+=['if(!q.bytes || input[q.bytes-1])return false;',f'{typ} {var}=({typ})input.data();']
            mode='string'
        elif name.startswith(('glGen','glDelete')):
            size='size_t(n)*4' if 'n' in names else 'size_t(count)*4'
            if name.startswith('glGen'):mode='out'
        elif name.startswith('glBuffer'):size='size_t(size)'
        elif name=='glDrawBuffers':size='size_t(n)*4'
        elif name.startswith('glInvalidate'):size='size_t(numAttachments)*4'
        elif name.startswith('glClearBuffer'):size='(buffer==GL_COLOR?16:4)'
        elif name.startswith('glSamplerParameter'):size='4'
        elif name=='glGetInternalformativ':mode,size='out','size_t(bufSize)*4'
        elif name.startswith('glUniform'):
            num=int(re.search(r'\d',name)[0])
            if 'Matrix' in name:num*=int(re.findall(r'\d',name)[-1])
            size=f'size_t(count)*{num*4}'
        elif name.startswith('glVertexAttrib'):size=str(int(re.search(r'\d',name)[0])*4)
        elif name.startswith('glTexParameter'): size='4'
        elif name.startswith('glGet'):
            mode='query'
            size='4'
            if name in ('glGetBooleanv','glGetFloatv','glGetIntegerv','glGetVertexAttribiv','glGetVertexAttribfv'):
                size='elements(pname)' + ('' if name=='glGetBooleanv' else '*4')
            if '64' in name:size='elements(pname)*8' if name=='glGetInteger64v' else '8'
            if name.startswith('glGetVertexAttribI'):size='elements(pname)*4'
            if name=='glGetActiveUniformBlockiv':
                size='blockBytes(program,uniformBlockIndex,pname)'
            if name in ('glGetUniformiv','glGetUniformfv','glGetUniformuiv'):
                size='uniformBytes(program,location)'
        else:raise ValueError(name)
        if mode=='in':
            incoming=var
            host+=[f'if(size_t({size})>MAX_GL || (q.bytes!=size_t({size})'+(' && q.bytes' if nullable else '')+'))return false;',
                   f'{typ} {var}=q.bytes?({typ})input.data():nullptr;']
            if nullable:size=f'{var}?({size}):0'
        if mode in ['out','query']:
            sync=True
            out,outsize=var,size
            host+=[f'size_t amount={size};if(amount>MAX_GL)return false;',
                   'result.resize('+('std::max<size_t>(4096,amount)' if mode=='query' else 'amount')+');',
                   f'{typ} {var}=({typ})result.data();']
            size='0'
    if name=='glBindVertexArray':
        after+=['GLint id=0;glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&id);active->elementBuffer=id;']
    if name=='glDeleteBuffers':
        after+=['for(int i=0;i<n;i++)active->forget(buffers[i]);']
    if name=='glBindBuffer':
        before+=['if(target==GL_ARRAY_BUFFER)active->arrayBuffer=buffer; if(target==GL_ELEMENT_ARRAY_BUFFER)active->elementBuffer=buffer;',
                 'if(target==GL_PIXEL_PACK_BUFFER)active->packBuffer=buffer;if(target==GL_PIXEL_UNPACK_BUFFER)active->unpackBuffer=buffer;']
    if name=='glDrawArrays':
        before+=['if(first<0 || count<0 || first>INT32_MAX-count || !active->prepare(first+count))return invalid();']
    if name in ('glEnableVertexAttribArray','glDisableVertexAttribArray'):
        before+=[f'if(index<16)active->enabled[index]={str("Enable" in name).lower()};']
    if name=='glPixelStorei':
        host+=['(isPack(pname)?pack:unpack).update(pname,param,es3);']
        before+=['(isPack(pname)?active->pack:active->unpack).update(pname,param,active->version==3);']
    if name=='glGetError':before+=['if(active->error){auto e=active->error;active->error=0;return e;}']
    if name in ('glBufferData','glBufferSubData'):
        before+=['if(size<0 || size>MAX_GL)return invalid();']
        if name=='glBufferData':
            before+=['if(active->version==2 && target==GL_ELEMENT_ARRAY_BUFFER && active->elementBuffer!=active->indexStage)',
                     '    active->indexData.set(active->elementBuffer,data,size);',
                     'if(target==GL_ARRAY_BUFFER)active->indexData.forget(active->arrayBuffer);']
        else:
            before+=['if(active->version==2 && target==GL_ELEMENT_ARRAY_BUFFER && active->elementBuffer!=active->indexStage)',
                     '    active->indexData.update(active->elementBuffer,offset,data,size);',
                     'if(target==GL_ARRAY_BUFFER)active->indexData.update(active->arrayBuffer,offset,data,size);']
    host+=[('reply.value=' if ret!='void' else '')+expr+';']
    if name in ('glDrawArrays','glDrawArraysInstanced','glDrawElements','glDrawElementsInstanced','glDrawRangeElements'):
        host.append('if (count > 0) ++draws;')
    if outsize!='0' and 'amount' in ' '.join(host):host+=['result.resize(amount);']
    host.append('respond='+str(sync).lower()+';break;')
    server+= [f'case {opcode}: {{',f'    static auto fn=proc<decltype(&{name})>("{name}");']+['    '+s for s in host]+['}']
    if 'uniformBytes' in outsize:outsize='64'
    if 'blockBytes' in outsize:outsize='MAX_GL'
    client+=['    '+s for s in before]
    prefix='return ('+ret+')' if ret!='void' else ''
    if ret=='GLsync':prefix='return (GLsync)(uintptr_t)'
    client+=[f'    {prefix}active->call({opcode},{{{",".join(scalars)}}},{incoming},{size},{out},{outsize},{str(sync).lower()});']
    client+=['    '+s for s in after]+['}']
for file,lines in [('guest.inc',client),('host.inc',server),('lookup.inc',lookup)]:
    (output/file).write_text('\n'.join(lines)+'\n')

# Mesa 的 SONAME 與框架的 libEGL 相同，必須從指定驅動取得函式。
egl=[]
for ret,name,signature in re.findall(r'^EGLAPI (.+?)EGLAPIENTRY (egl\w+) \((.+?)\);',
                                    (include/'EGL/egl.h').read_text(),re.M):
    if name in ('eglCreatePbufferSurface','eglDestroySurface','eglMakeCurrent','eglCreateContext',
                'eglDestroyContext','eglSwapBuffers','eglGetProcAddress','eglGetError'):
        continue
    args=[] if signature=='void' else [re.search(r'(\w+)$',p.strip())[1] for p in signature.split(',')]
    egl+=[f'extern "C" {ret} {name}({signature}) {{',
          f'    auto fn=SW({name});if(!fn)return {{}};return fn({",".join(args)});','}']
(output/'egl.inc').write_text('\n'.join(egl)+'\n')
