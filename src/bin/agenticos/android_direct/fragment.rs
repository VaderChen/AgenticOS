//! 單一 Activity 內無畫面的原生 Fragment。先提交交易，再於主執行緒依序送出回呼。
use super::*;
const MANAGER: &str = "Landroid/app/FragmentManager;";
const TX: &str = "Landroid/app/FragmentTransaction;";
const FRAGMENT: &str = "Landroid/app/Fragment;";
#[derive(Default)]
pub struct Fragments {
    manager: u32,
    transactions: HashMap<u32, Vec<(u32, u32)>>,
    pending: std::collections::VecDeque<(u32, u32)>,
    active: Vec<(u32, u32, u8)>,
    stage: u8,
    executing: bool,
}
impl App {
    pub fn fragment_manager(&mut self, id: u32) -> Result<u32> {
        ensure!(id == self.activity, "尚不支援其他 Activity 的 Fragment");
        if self.fragments.manager == 0 {
            self.fragments.manager = self.named(MANAGER, "")?;
        }
        Ok(self.fragments.manager)
    }
    pub fn fragment_stage(&mut self, stage: u8) -> Result<()> {
        self.fragments.stage = stage;
        self.execute_fragments()?;
        Ok(())
    }
    fn execute_fragments(&mut self) -> Result<bool> {
        if self.fragments.executing {
            return self.exception(
                "Ljava/lang/IllegalStateException;",
                "正在執行 Fragment 交易",
            );
        }
        let changed = !self.fragments.pending.is_empty();
        self.fragments.executing = true;
        let result = self.dispatch_fragments();
        self.fragments.executing = false;
        result.map(|_| changed)
    }
    fn dispatch_fragments(&mut self) -> Result<()> {
        loop {
            while let Some((id, tag)) = self.fragments.pending.pop_front() {
                if self.fragments.active.iter().any(|&(f, _, _)| id == f) {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "重複加入 Fragment");
                }
                self.fragments.active.push((id, tag, 0));
            }
            let stage = self.fragments.stage;
            for i in 0..self.fragments.active.len() {
                let (id, _, current) = self.fragments.active[i];
                for step in (stage + 1..=current).rev() {
                    self.fragments.active[i].2 = step - 1;
                    let name = match step {
                        4 => "onPause",
                        3 => "onStop",
                        2 => "onDestroy",
                        1 => "onDetach",
                        _ => bail!("Fragment 生命週期錯誤"),
                    };
                    self.lifecycle(id, name, "()V", &[id])?;
                }
                for step in current + 1..=stage {
                    self.fragments.active[i].2 = step;
                    match step {
                        1 => {
                            self.lifecycle(
                                id,
                                "onAttach",
                                "(Landroid/content/Context;)V",
                                &[id, self.activity],
                            )?;
                            self.lifecycle(id, "onCreate", "(Landroid/os/Bundle;)V", &[id, 0])?;
                        }
                        2 => self.lifecycle(
                            id,
                            "onActivityCreated",
                            "(Landroid/os/Bundle;)V",
                            &[id, 0],
                        )?,
                        3 => self.lifecycle(id, "onStart", "()V", &[id])?,
                        4 => self.lifecycle(id, "onResume", "()V", &[id])?,
                        _ => bail!("Fragment 生命週期錯誤"),
                    }
                }
            }
            if self.fragments.pending.is_empty() {
                return Ok(());
            }
        }
    }
    pub fn fragment_call(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let [id, params @ ..] = args else {
            bail!("缺少 Fragment 物件")
        };
        let id = *id;
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), params) {
            (MANAGER, "beginTransaction", "()Landroid/app/FragmentTransaction;", [])
                if id == self.fragments.manager =>
            {
                let tx = self.named(TX, "")?;
                self.fragments.transactions.insert(tx, vec![]);
                Ok(tx)
            }
            (
                TX,
                "add",
                "(Landroid/app/Fragment;Ljava/lang/String;)Landroid/app/FragmentTransaction;",
                [fragment, tag],
            ) => {
                ensure!(
                    self.is_type(*fragment, FRAGMENT)?
                        && (*tag == 0 || self.obj(*tag)?.ty == "Ljava/lang/String;"),
                    "Fragment 或標籤錯誤"
                );
                self.charge(32)?;
                self.fragments
                    .transactions
                    .get_mut(&id)
                    .context("Fragment 交易已結束")?
                    .push((*fragment, *tag));
                Ok(id)
            }
            (TX, "commit" | "commitAllowingStateLoss", "()I", []) => {
                self.fragments.pending.extend(
                    self.fragments
                        .transactions
                        .remove(&id)
                        .context("Fragment 交易已結束")?,
                );
                Ok(u32::MAX)
            }
            (MANAGER, "findFragmentByTag", "(Ljava/lang/String;)Landroid/app/Fragment;", [tag]) => {
                Ok(self
                    .fragments
                    .active
                    .iter()
                    .rev()
                    .find(|&&(_, t, _)| *tag != 0 && self.equal(*tag, t))
                    .map_or(0, |&(id, _, _)| id))
            }
            (MANAGER, "executePendingTransactions", "()Z", []) => {
                Ok(self.execute_fragments()? as u32)
            }
            (
                FRAGMENT,
                "<init>" | "onStart" | "onResume" | "onPause" | "onStop" | "onDestroy" | "onDetach",
                "()V",
                [],
            )
            | (FRAGMENT, "onCreate" | "onActivityCreated", "(Landroid/os/Bundle;)V", [_])
            | (FRAGMENT, "onAttach", "(Landroid/content/Context;)V", [_]) => Ok(0),
            (FRAGMENT, "getActivity", "()Landroid/app/Activity;", [])
            | (FRAGMENT, "getContext", "()Landroid/content/Context;", []) => Ok(
                if self
                    .fragments
                    .active
                    .iter()
                    .any(|&(f, _, s)| f == id && s > 0)
                {
                    self.activity
                } else {
                    0
                },
            ),
            _ => bail!("尚未支援此 Fragment API"),
        }
    }
}
