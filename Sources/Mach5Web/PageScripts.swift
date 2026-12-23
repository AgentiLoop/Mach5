// Scripts put into every page. The pop-up menus come from MacXT's browser.
enum PageScripts {
    /// A drag of this Mac's would take the mouse away from X51 with its button still down.
    static let noDrags = "addEventListener('dragstart', event => event.preventDefault(), true)"

    /// What a page copies goes to X51's clipboard, not straight to this Mac's. That one holds text only.
    /// As in WebKit itself, a page may only copy when it has just been clicked or typed in.
    static let copying = """
        (() => {
          const handler = webkit.messageHandlers.mach5Clipboard;
          const refusal = () => new DOMException('The page may not copy this now.', 'NotAllowedError');
          const keep = text => handler.postMessage(text).then(() => undefined, () => { throw refusal(); });
          const mayCopy = () => navigator.userActivation?.isActive ?? true;

          if (globalThis.Clipboard) {
            Clipboard.prototype.writeText = async function writeText(text) {
              if (!mayCopy()) throw refusal();
              await keep(String(text));
            };
            Clipboard.prototype.write = async function write(items) {
              if (!mayCopy()) throw refusal();
              const item = [...items].find(item => item.types.includes('text/plain'));
              if (!item) throw refusal();
              const text = await item.getType('text/plain');
              await keep(typeof text === 'string' ? text : await text.text());
            };
          }

          const execute = Document.prototype.execCommand;
          Document.prototype.execCommand = function execCommand(command, ...rest) {
            const name = String(command).toLowerCase();
            if (name !== 'copy' && name !== 'cut') return execute.call(this, command, ...rest);
            if (!mayCopy()) return false;
            let active = this.activeElement;
            while (active?.shadowRoot?.activeElement) active = active.shadowRoot.activeElement;
            const isField = /^(INPUT|TEXTAREA)$/.test(active?.tagName), selection = this.getSelection();
            const start = selection?.anchorNode;
            const target = isField ? active : (start?.nodeType === Node.TEXT_NODE ? start.parentElement : start) ?? this.body ?? this;
            // The page may put something else in place of what is selected.
            const event = new ClipboardEvent(name, { bubbles: true, cancelable: true, composed: true, clipboardData: new DataTransfer() });
            const isPlain = target.dispatchEvent(event);
            const text = !isPlain ? event.clipboardData.getData('text/plain')
              : !isField ? String(selection ?? '')
              : active.type === 'password' || active.selectionStart == null ? '' : active.value.substring(active.selectionStart, active.selectionEnd);
            if (!text) return false;
            keep(text).catch(() => {});
            if (name === 'cut' && isPlain) execute.call(this, 'delete');
            return true;
          };
        })();
        """

    /// Ends once the page has drawn something of its own.
    static let firstPaint = """
        await new Promise(done => new PerformanceObserver(list => {
          if (list.getEntriesByName('first-contentful-paint').length) requestAnimationFrame(() => done());
        }).observe({ type: 'paint', buffered: true }))
        """

    /// Ends when the page draws itself at its new size, or is waited for at another one. Not by
    /// animation frames, which a page nobody can see does not get. An observer is first told
    /// just before the page is drawn, after its own handlers of the new size.
    static let drawnAtSize = """
        const turn = globalThis.mach5Turn = (globalThis.mach5Turn ?? 0) + 1;
        const isCurrent = () => turn === globalThis.mach5Turn;
        while (isCurrent() && (Math.abs(innerWidth - width) > 1 || Math.abs(devicePixelRatio - scale) > 0.01)) await new Promise(done => setTimeout(done, 8));
        if (isCurrent()) await new Promise(done => new ResizeObserver((_, observer) => { observer.disconnect(); done(); }).observe(document.documentElement));
        """

    /// Pop-up menus (`<select>`) drawn inside the page. WebKit would show a native Mac menu
    /// beside a window that is on no screen, where the guest can neither see nor click it.
    ///
    /// For an ordinary single-choice `select`: pressing it opens a list below (or above,
    /// if there is more room there) and pressing it again closes it; letting go over a
    /// usable row chooses that row. Up and down arrows step through usable options, space
    /// opens and closes, Return and Escape close. Losing focus, scrolling elsewhere or
    /// resizing closes the list. The open list is a `mach5-select-list` element and each row, choice or group label, is a `mach5-option` element.
    static let selectMenus = """
        (() => {
          if (globalThis.__mach5Menus) return;
          globalThis.__mach5Menus = true;

          const menuable = el => el instanceof HTMLSelectElement && !el.multiple && !el.disabled && el.size <= 1;
          const usable = o => o && !o.disabled && !(o.parentElement instanceof HTMLOptGroupElement && o.parentElement.disabled);

          const state = { select: null, list: null, swallowClick: false };

          function close() {
            if (state.list) state.list.remove();
            state.list = null;
            state.select = null;
          }

          function choose(select, index) {
            if (index < 0 || index === select.selectedIndex) return;
            select.selectedIndex = index;
            select.dispatchEvent(new Event('input', { bubbles: true }));
            select.dispatchEvent(new Event('change', { bubbles: true }));
          }

          function row(tag, text, styles) {
            const r = document.createElement(tag);
            r.textContent = text;
            Object.assign(r.style, { display: 'block', padding: '2px 8px', whiteSpace: 'pre', cursor: 'default' }, styles);
            return r;
          }

          function open(select) {
            close();
            const list = document.createElement('mach5-select-list');
            const box = select.getBoundingClientRect();
            Object.assign(list.style, {
              position: 'fixed', zIndex: '2147483647', display: 'block', boxSizing: 'border-box',
              background: 'white', color: 'black', border: '1px solid black', overflowY: 'auto',
              font: getComputedStyle(select).font, minWidth: box.width + 'px', textAlign: 'left'
            });
            let current = null;
            for (const child of select.children) {
              const options = child instanceof HTMLOptGroupElement ? [child, ...child.children] : [child];
              for (const item of options) {
                if (item instanceof HTMLOptGroupElement) {
                  list.appendChild(row('mach5-option', item.label, { fontWeight: 'bold', color: '#444' }));
                } else if (item instanceof HTMLOptionElement) {
                  const chosen = item.index === select.selectedIndex;
                  const r = row('mach5-option', item.label || item.text, !usable(item) ? { color: '#888' } : chosen ? { background: 'black', color: 'white' } : {});
                  r.mach5Index = item.index;
                  if (usable(item)) {
                    r.addEventListener('mouseenter', () => { r.style.background = 'black'; r.style.color = 'white'; });
                    r.addEventListener('mouseleave', () => { r.style.background = chosen ? 'black' : ''; r.style.color = chosen ? 'white' : ''; });
                  }
                  if (chosen) current = r;
                  list.appendChild(r);
                }
              }
            }
            document.documentElement.appendChild(list);

            const below = innerHeight - box.bottom, above = box.top;
            const room = Math.max(40, below >= above ? below : above);
            const height = Math.min(list.scrollHeight, room);
            list.style.maxHeight = room + 'px';
            list.style.top = (below >= above ? box.bottom : box.top - height) + 'px';
            const width = Math.max(box.width, list.offsetWidth);
            list.style.left = Math.max(0, Math.min(box.left, innerWidth - width)) + 'px';
            if (current) list.scrollTop = current.offsetTop - (list.clientHeight - current.offsetHeight) / 2;

            list.addEventListener('mousedown', e => { e.preventDefault(); e.stopPropagation(); }, true);
            list.addEventListener('mouseup', e => {
              const r = e.target.closest?.('mach5-option');
              if (r && r.mach5Index !== undefined && usable(select.options[r.mach5Index])) {
                choose(select, r.mach5Index);
                state.swallowClick = true;
                close();
              }
            });
            state.select = select;
            state.list = list;
          }

          function step(select, direction) {
            let i = select.selectedIndex;
            do { i += direction; } while (i >= 0 && i < select.options.length && !usable(select.options[i]));
            if (i >= 0 && i < select.options.length) choose(select, i);
            if (state.select === select) open(select);
          }

          addEventListener('mousedown', e => {
            state.swallowClick = false; // a choice may have had no click after it; this one counts
            if (state.list && state.list.contains(e.target)) return;
            const select = e.target.closest?.('select');
            if (e.button !== 0 || !menuable(select)) { close(); return; }
            e.preventDefault();
            select.focus({ preventScroll: true });
            if (state.select === select) close(); else open(select);
          }, true);

          addEventListener('click', e => {
            if (!state.swallowClick && !(state.list && state.list.contains(e.target))) return;
            state.swallowClick = false;
            e.preventDefault();
            e.stopPropagation();
          }, true);

          const handled = { ArrowUp: -1, ArrowDown: 1, ' ': 0, Enter: 0, Escape: 0 };
          addEventListener('keydown', e => {
            const select = e.target;
            if (!menuable(select) || !(e.key in handled)) return;
            e.preventDefault();
            e.stopPropagation();
            if (e.key === 'ArrowUp' || e.key === 'ArrowDown') step(select, handled[e.key]);
            else if (e.key === ' ') { if (state.select === select) close(); else open(select); }
            else close();
          }, true);

          addEventListener('keypress', e => {
            if (menuable(e.target) && (e.key === ' ' || e.key === 'Enter')) { e.preventDefault(); e.stopPropagation(); }
          }, true);

          // Only real focus changes, deferred so a press on the list is not lost to the blur.
          addEventListener('focusout', e => {
            const select = e.target;
            if (e.isTrusted && select === state.select) setTimeout(() => { if (state.select === select && document.activeElement !== select) close(); });
          }, true);
          addEventListener('scroll', e => { if (state.list && !(e.target instanceof Node && state.list.contains(e.target))) close(); }, true);
          addEventListener('resize', close);
        })();
        """
}
