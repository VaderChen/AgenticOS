(() => {
  function installIconActions() {
    const buttons = [...document.querySelectorAll("button[data-aos-icon]")];
    if (!buttons.length || !CSS.supports("mask-image", "linear-gradient(black, black)")) return;

    // 保留原本的按鈕文字作為無障礙名稱以及舊版引擎的呈現。
    for (const button of buttons) {
      if (!button.textContent.trim() || !getComputedStyle(button).getPropertyValue("--aos-icon")) continue;
      const label = document.createElement("span");
      label.className = "aos-icon-label";
      label.textContent = button.textContent.trim();
      button.replaceChildren(label);
      button.classList.add("aos-icon-action");
    }

    const hint = document.createElement("span");
    hint.className = "aos-icon-hint";
    hint.setAttribute("aria-hidden", "true");
    let active;
    let focused = false;

    function hide() {
      active = null;
      hint.remove();
    }
    function show(button, keyboard) {
      if (!button) return;
      active = button;
      focused = keyboard;
      const detail = button.getAttribute("aria-description");
      hint.textContent = detail ? button.textContent + " · " + detail : button.textContent;
      document.body.append(hint);
      const bounds = button.getBoundingClientRect();
      const left = bounds.left + (bounds.width - hint.offsetWidth) / 2;
      const below = bounds.bottom + hint.offsetHeight <= innerHeight - 4;
      hint.style.left = Math.max(6, Math.min(left, innerWidth - hint.offsetWidth - 6)) + "px";
      hint.style.top = (below ? bounds.bottom : Math.max(4, bounds.top - hint.offsetHeight)) + "px";
    }
    const action = element => element?.closest?.("button.aos-icon-action");
    document.addEventListener("pointerover", event => {
      if (event.pointerType !== "touch") show(action(event.target), false);
    });
    document.addEventListener("pointerout", event => {
      if (!active || focused || (event.target !== hint && !active.contains(event.target))) return;
      if (event.relatedTarget !== hint && !active.contains(event.relatedTarget)) hide();
    });
    document.addEventListener("focusin", event => {
      if (event.target.matches(":focus-visible")) show(action(event.target), true);
    });
    document.addEventListener("focusout", event => {
      if (event.target === active) hide();
    });
    document.addEventListener("pointerdown", hide);
    document.addEventListener("keydown", event => {
      if (event.key === "Escape") hide();
    });
    addEventListener("resize", hide);
    addEventListener("scroll", hide, true);
  }

  if (document.readyState === "complete") installIconActions();
  else addEventListener("load", installIconActions, {once: true});
})();
