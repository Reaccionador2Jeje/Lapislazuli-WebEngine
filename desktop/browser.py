"""Classic Tk window for Lapislazuli's native display list."""
import math
import queue
import subprocess
import sys
import threading
import tkinter as tk
from pathlib import Path
from tkinter import ttk, filedialog
from urllib.parse import urljoin, urlsplit, unquote
from urllib.request import HTTPRedirectHandler, build_opener, Request

BASE = Path(__file__).resolve().parent
RENDER = BASE.parent / 'build' / 'lapis-render'
LIMIT = 2 * 1024 * 1024
HOME = 'about:home'


class WebRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if urlsplit(newurl).scheme not in ('http', 'https'):
            raise ValueError('Redirección bloqueada')
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def destination(base, href):
    url = urljoin(base, href.strip())
    scheme = urlsplit(url).scheme
    if scheme in ('http', 'https') or (scheme == 'file' and urlsplit(base).scheme == 'file'):
        return url
    if base == HOME and url == 'about:demo':
        return url
    raise ValueError('Enlace no admitido')


def load(url):
    parts = urlsplit(url)
    if url in (HOME, 'about:demo'):
        return url, (BASE / (url[6:] + '.html')).read_bytes()
    if parts.scheme == 'file' and not parts.netloc:
        path = Path(unquote(parts.path))
        if path.suffix.lower() not in ('.html', '.htm') or not path.is_file():
            raise ValueError('Selecciona un archivo HTML')
        with path.open('rb') as stream:
            data = stream.read(LIMIT + 1)
    elif parts.scheme in ('http', 'https'):
        request = Request(url, headers={'User-Agent': 'Lapislazuli/0.9', 'Accept': 'text/html'})
        with build_opener(WebRedirect).open(request, timeout=10) as stream:
            if stream.headers.get_content_type() not in ('text/html', 'application/xhtml+xml'):
                raise ValueError('Esta versión solo muestra HTML')
            url = stream.geturl()
            data = stream.read(LIMIT + 1)
            if len(data) <= LIMIT:
                data = data.decode(stream.headers.get_content_charset() or 'utf-8', 'replace').encode()
    else:
        raise ValueError('Dirección no admitida')
    if len(data) > LIMIT:
        raise ValueError('La página supera 2 MiB')
    return url, data


def render(data, width, height):
    output = subprocess.run([str(RENDER), str(width), str(height)], input=data,
                            capture_output=True, timeout=8, check=True).stdout
    commands = []
    for row in output.decode('ascii').splitlines():
        kind, *values = row.split()
        text = '' if kind == 'size' else bytes.fromhex(values.pop()[1:]).decode('utf8', 'replace')
        numbers = list(map(float, values))
        if not all(math.isfinite(v) and abs(v) < 100_000_000 for v in numbers):
            raise ValueError('Dimensiones inválidas')
        commands.append((kind, numbers, text))
    return commands


class Browser:
    def __init__(self, root):
        self.root = root
        root.geometry('960x660')
        root.minsize(460, 280)
        root.title('Lapislazuli')
        self.history, self.index, self.page = [], -1, None
        self.results = queue.Queue()
        self.serial, self.resize, self.busy = 0, None, False
        bar = ttk.Frame(root, padding=5)
        bar.pack(fill='x')
        for label, action in [('←', lambda: self.move(-1)), ('→', lambda: self.move(1)),
                              ('Recargar', self.reload), ('Inicio', lambda: self.go(HOME)),
                              ('Abrir…', self.open_file)]:
            ttk.Button(bar, text=label, width=len(label)+2, command=action).pack(side='left')
        self.address = ttk.Entry(bar)
        self.address.pack(side='left', fill='x', expand=True, padx=5)
        self.address.bind('<Return>', self.enter)
        ttk.Button(bar, text='Ir', width=4, command=self.enter).pack(side='left')
        self.status = ttk.Label(root, relief='sunken', anchor='w', padding=3)
        self.status.pack(side='bottom', fill='x')
        self.canvas = c = tk.Canvas(root, bg='white', highlightthickness=0)
        for side, orient, view in [('bottom', 'horizontal', c.xview), ('right', 'vertical', c.yview)]:
            scroll = ttk.Scrollbar(root, orient=orient, command=view)
            scroll.pack(side=side, fill='x' if side == 'bottom' else 'y')
            c.configure(**{('x' if side == 'bottom' else 'y')+'scrollcommand': scroll.set})
        c.pack(fill='both', expand=True)
        c.bind('<Configure>', self.reflow)
        c.bind('<Button-1>', self.click)
        c.bind('<Motion>', self.hover)
        c.bind('<Button-4>', lambda e: c.yview_scroll(-3, 'units'))
        c.bind('<Button-5>', lambda e: c.yview_scroll(3, 'units'))
        c.bind('<MouseWheel>', lambda e: c.yview_scroll(-3 if e.delta > 0 else 3, 'units'))
        root.bind('<Control-l>', self.focus)
        root.bind('<Control-o>', lambda e: self.open_file())
        root.bind('<F5>', lambda e: self.reload())
        root.bind('<Alt-Left>', lambda e: self.move(-1))
        root.bind('<Alt-Right>', lambda e: self.move(1))
        self.links = []
        self.poll()

    def focus(self, event):
        self.address.focus_set()
        self.address.selection_range(0, 'end')
        return 'break'

    def enter(self, event=None):
        url = self.address.get().strip()
        if url:
            self.go(url if url.startswith(('https://', 'http://', 'file://', 'about:')) else 'https://' + url)

    def open_file(self):
        name = filedialog.askopenfilename(filetypes=[('HTML', '*.html *.htm')])
        if name:
            self.go(Path(name).resolve().as_uri())

    def move(self, delta):
        target = self.index + delta
        if 0 <= target < len(self.history):
            self.go(self.history[target], target)

    def reload(self):
        if self.page:
            self.go(self.page[0], self.index)

    def reflow(self, event=None):
        if self.resize:
            self.root.after_cancel(self.resize)
        self.resize = self.root.after(220, self.refresh)

    def refresh(self):
        self.resize = None
        if self.page and not self.busy:
            self.go(self.page[0], self.index, self.page[1])

    def dimensions(self):
        return self.canvas.winfo_width(), self.canvas.winfo_height()

    def go(self, url, index=None, cached=None):
        self.serial += 1
        self.busy = True
        serial, size = self.serial, self.dimensions()
        if cached is None:
            self.status.config(text='Cargando ' + url)
        def worker():
            try:
                page = load(url) if cached is None else (url, cached)
                result = page, render(page[1], *size)
            except Exception as exc:
                result = exc
            self.results.put((serial, size, index, cached is not None, result))
        threading.Thread(target=worker, daemon=True).start()

    def poll(self):
        self.root.after(40, self.poll)
        try:
            serial, size, index, resized, result = self.results.get_nowait()
        except queue.Empty:
            return
        if serial != self.serial:
            return
        self.busy = False
        if isinstance(result, Exception):
            self.status.config(text='Error al abrir la página · ' + str(result))
            if self.page:
                self.set_address(self.page[0])
            return
        page, commands = result
        self.page = page
        if index is None:
            self.history[self.index+1:] = [page[0]]
            self.index += 1
        else:
            self.index = index
        if not resized:
            self.set_address(page[0])
            self.canvas.yview_moveto(0)
            self.canvas.xview_moveto(0)
        self.paint(commands)
        self.status.config(text='Listo · Lapislazuli')
        if size != self.dimensions():
            self.reflow()

    def set_address(self, url):
        self.address.delete(0, 'end')
        self.address.insert(0, url)

    def paint(self, commands):
        c = self.canvas
        c.delete('all')
        self.links.clear()
        for kind, values, text in commands:
            if kind == 'title':
                self.root.title((text.strip() or self.page[0])[:100] + ' — Lapislazuli')
            elif kind == 'size':
                width, height = values
            else:
                x, y, w, h, *style = values
                rect = (x, y, x+w, y+h)
                if kind == 'link':
                    self.links.append((rect, text))
                    continue
                rgb, stroke, font, bold, italic = style
                color = f'#{int(rgb):06x}'
                if kind == 'text':
                    face = ('bold' if bold else 'normal') + (' italic' if italic else '')
                    c.create_text(x, y, anchor='nw', text=text, fill=color,
                                  font=('DejaVu Sans', -max(1, min(160, round(font))), *face.split()))
                elif kind == 'fill':
                    c.create_rectangle(*rect, fill=color, outline='')
                else:
                    c.create_rectangle(*rect, outline=color if kind == 'border' else '#aaaaaa',
                                       width=max(1, min(80, stroke)))
        bounds = c.bbox('all') or (0, 0, 0, 0)
        c.config(scrollregion=(0, 0, max(width, bounds[2]), max(height, bounds[3])))

    def hit(self, e):
        x, y = self.canvas.canvasx(e.x), self.canvas.canvasy(e.y)
        for (left, top, right, bottom), href in reversed(self.links):
            if left <= x <= right and top <= y <= bottom:
                return href

    def hover(self, e):
        href = self.hit(e)
        self.canvas.config(cursor='hand2' if href else '')
        if href:
            self.status.config(text=href)
        elif getattr(self, 'hovered', False) and not self.busy:
            self.status.config(text='Listo · Lapislazuli')
        self.hovered = bool(href)

    def click(self, e):
        href = self.hit(e)
        if href:
            try:
                self.go(destination(self.page[0], href))
            except ValueError as exc:
                self.status.config(text=str(exc))


if __name__ == '__main__':
    root = tk.Tk()
    browser = Browser(root)
    root.update_idletasks()
    browser.go(sys.argv[1] if len(sys.argv) > 1 else HOME)
    root.mainloop()
