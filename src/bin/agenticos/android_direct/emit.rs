pub struct Emitter {
    a: Assembler,
    end: DynamicLabel,
    labels: HashMap<usize, DynamicLabel>,
    continuations: Vec<DynamicLabel>,
    bindings: Vec<Box<dyn Any>>,
}

impl Emitter {
    pub fn new() -> Result<Self> {
        let mut a = Assembler::new()?;
        let end = a.new_dynamic_label();
        emit!(a,[; stp x19,x30,[sp,#-16]!; mov x19,x0],[; push r12; mov r12,rdi]);
        Ok(Self {
            a,
            end,
            labels: HashMap::new(),
            continuations: Vec::new(),
            bindings: Vec::new(),
        })
    }
    // 只在 invoke 邊界登記。一般呼叫沿用入口 0，恢復入口另放在 ret 之後。
    pub fn checkpoint(&mut self, pc: usize) -> usize {
        let index = self.continuations.len();
        let entry = self.label(pc);
        self.continuations.push(entry);
        index
    }
    pub fn finish(mut self, regs: usize, ins: usize) -> Result<Method> {
        self.helper(|_| bail!("DEX 方法沒有返回指令"));
        let mut a = self.a;
        let end = self.end;
        emit!(a,[; =>end; ldp x19,x30,[sp],#16; ret],[; =>end; pop r12; ret]);
        let mut continuations = Vec::with_capacity(self.continuations.len());
        for entry in self.continuations {
            continuations.push(a.offset());
            emit!(a,[; stp x19,x30,[sp,#-16]!; mov x19,x0; b =>entry],
                    [; push r12; mov r12,rdi; jmp =>entry]);
        }
        ensure!(a.offset().0 <= 2 * 1024 * 1024, "原生方法及恢復入口過大");
        a.commit().context("DEX 跳躍未指向指令邊界或距離過長")?;
        let code = a
            .finalize()
            .map_err(|_| anyhow::anyhow!("無法完成原生編譯"))?;
        Ok(Method {
            reused: Default::default(),
            code,
            _bindings: self.bindings,
            continuations,
            regs,
            ins,
        })
    }
    fn label(&mut self, pc: usize) -> DynamicLabel {
        *self
            .labels
            .entry(pc)
            .or_insert_with(|| self.a.new_dynamic_label())
    }
    pub fn mark(&mut self, pc: usize) -> Result<()> {
        ensure!(self.a.offset().0 < 900_000, "原生方法過大");
        let target = self.label(pc);
        self.a.dynamic_label(target);
        Ok(())
    }
    pub fn constant(&mut self, dst: usize, value: u32) {
        let a = &mut self.a;
        let d = (dst * 4) as i32;
        emit!(a,[; movz w9,#value&65535; movk w9,#value>>16,LSL #16; str w9,[x19,#d as u32]],
                [; mov DWORD [r12+d],value as i32]);
    }
    pub fn copy(&mut self, dst: usize, src: usize) {
        let a = &mut self.a;
        let (d, s) = ((dst * 4) as i32, (src * 4) as i32);
        emit!(a,[; ldr w9,[x19,#s as u32]; str w9,[x19,#d as u32]],
                [; mov eax,DWORD [r12+s]; mov DWORD [r12+d],eax]);
    }
    // 兩種主機的 32 位元運算皆自然截斷，移位量只取低五位。
    pub fn integer(&mut self, op: u8, dst: usize, lhs: usize, rhs: usize) -> Result<()> {
        let a = &mut self.a;
        let (d, x, y) = ((dst * 4) as i32, (lhs * 4) as i32, (rhs * 4) as i32);
        emit!(a,[; ldr w9,[x19,#x as u32]; ldr w10,[x19,#y as u32]],
                [; mov eax,DWORD [r12+x]; mov ecx,DWORD [r12+y]]);
        match op {
            0 => emit!(a,[; add w9,w9,w10],[; add eax,ecx]),
            1 => emit!(a,[; sub w9,w9,w10],[; sub eax,ecx]),
            2 => emit!(a,[; mul w9,w9,w10],[; imul eax,ecx]),
            5 => emit!(a,[; and w9,w9,w10],[; and eax,ecx]),
            6 => emit!(a,[; orr w9,w9,w10],[; or eax,ecx]),
            7 => emit!(a,[; eor w9,w9,w10],[; xor eax,ecx]),
            8 => emit!(a,[; lslv w9,w9,w10],[; shl eax,cl]),
            9 => emit!(a,[; asrv w9,w9,w10],[; sar eax,cl]),
            10 => emit!(a,[; lsrv w9,w9,w10],[; shr eax,cl]),
            _ => bail!("整數運算無效"),
        }
        emit!(a,[; str w9,[x19,#d as u32]],[; mov DWORD [r12+d],eax]);
        Ok(())
    }
    pub fn ret(&mut self, src: usize) {
        let a = &mut self.a;
        let s = (src * 4) as i32;
        let end = self.end;
        emit!(a,[; ldr w0,[x19,#s as u32]; b =>end],[; mov eax,DWORD [r12+s]; jmp =>end]);
    }
    pub fn jump(&mut self, pc: usize, offset: i32, cond: Option<(u8, usize, usize)>) -> Result<()> {
        let dest = pc
            .checked_add_signed(offset as isize)
            .context("DEX 跳躍越界")?;
        let target = self.label(dest);
        if dest <= pc {
            self.helper(|f| f.app.tick())
        }
        let a = &mut self.a;
        if let Some((op, left, right)) = cond {
            let (l, r) = ((left * 4) as i32, (right * 4) as i32);
            emit!(a,[; ldr w9,[x19,#l as u32]; ldr w10,[x19,#r as u32]; cmp w9,w10],
                    [; mov eax,DWORD [r12+l]; cmp eax,DWORD [r12+r]]);
            match op {
                0 => emit!(a,[; b.eq =>target],[; je =>target]),
                1 => emit!(a,[; b.ne =>target],[; jne =>target]),
                2 => emit!(a,[; b.lt =>target],[; jl =>target]),
                3 => emit!(a,[; b.ge =>target],[; jge =>target]),
                4 => emit!(a,[; b.gt =>target],[; jg =>target]),
                5 => emit!(a,[; b.le =>target],[; jle =>target]),
                _ => bail!("無效的比較條件"),
            }
        } else {
            emit!(a,[; b =>target],[; jmp =>target])
        }
        Ok(())
    }
    pub fn helper<F: Fn(&mut Frame) -> Result<()> + 'static>(&mut self, body: F) {
        // 各呼叫點直接連到對應的 Rust 函式，沒有取指或 opcode 分派迴圈。
        extern "C" fn invoke<F: Fn(&mut Frame) -> Result<()>>(frame: &mut Frame, body: &F) -> u32 {
            if let Err(e) = body(frame) {
                frame.error = Some(e);
                return 1;
            }
            0
        }
        let body = Box::new(body);
        let ptr = (&*body as *const F) as usize;
        self.bindings.push(body);
        let func = invoke::<F> as *const () as usize;
        let a = &mut self.a;
        let end = self.end;
        emit!(a,[
            ; mov x0,x19
            ; movz x1,#ptr as u32&65535
            ; movk x1,#(ptr>>16) as u32&65535,LSL #16
            ; movk x1,#(ptr>>32) as u32&65535,LSL #32
            ; movk x1,#(ptr>>48) as u32,LSL #48
            ; movz x9,#func as u32&65535
            ; movk x9,#(func>>16) as u32&65535,LSL #16
            ; movk x9,#(func>>32) as u32&65535,LSL #32
            ; movk x9,#(func>>48) as u32,LSL #48
            ; blr x9
            ; cbnz w0,=>end
        ],[; mov rdi,r12; mov rsi,QWORD ptr as i64; mov rax,QWORD func as i64; call rax; test eax,eax; jnz =>end]);
    }
}
