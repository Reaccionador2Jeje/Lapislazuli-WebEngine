import os
import time
import unittest
from types import SimpleNamespace
from unittest.mock import patch
from email.message import Message
from io import BytesIO

from browser import BASE, Browser, HOME, destination, load, render, tk


class BrowserTests(unittest.TestCase):
    def test_page(self):
        commands = render(load(HOME)[1], 800, 600)
        self.assertIn(('title', [], 'Inicio'), commands)
        self.assertEqual([t for k, _, t in commands if k == 'link'],
                         ['about:demo', 'https://example.org/'])
        demo = render(load((BASE / 'demo.html').as_uri())[1], 480, 480)
        self.assertEqual([v[4] for k, v, _ in demo if k == 'fill'], [0xe6edf6, 0xf7eacb])
        self.assertTrue(any(k == 'text' and v[7] and 'hermanos' in t for k,v,t in demo))

    def test_urls(self):
        self.assertEqual(destination('https://example.org/a/b', '../c'), 'https://example.org/c')
        for href in ('file:///tmp/test.html', 'javascript:void(0)', 'data:text/html,bad'):
            with self.assertRaises(ValueError):
                destination('https://example.org/', href)

    @patch('browser.build_opener')
    def test_response(self, opener):
        response = BytesIO(b'<html><body><p>caf\xe9</p></body></html>')
        response.headers = Message()
        response.headers['Content-Type'] = 'text/html; charset=iso-8859-1'
        response.geturl = lambda: 'https://example.org/new'
        opener.return_value.open.return_value = response
        url, data = load('https://example.org/')
        self.assertEqual(url, response.geturl())
        self.assertIn('café'.encode(), data)

    @unittest.skipUnless(os.environ.get('DISPLAY'), 'Requires an X display')
    def test_window(self):
        root = tk.Tk()
        self.addCleanup(root.destroy)
        app = Browser(root)
        root.update_idletasks()

        def wait_for(url):
            deadline = time.monotonic() + 5
            while app.busy and time.monotonic() < deadline:
                root.update()
                time.sleep(.01)
            self.assertFalse(app.busy)
            self.assertEqual(app.address.get(), url)
            self.assertTrue(app.canvas.find_all())

        app.go(HOME)
        wait_for(HOME)
        (x, y, _, _), _ = app.links[0]
        app.click(SimpleNamespace(x=x+4, y=y+4))
        wait_for('about:demo')
        app.move(-1)
        wait_for(HOME)
        app.move(1)
        wait_for('about:demo')
        app.reload()
        wait_for('about:demo')
        self.assertEqual(app.history, [HOME, 'about:demo'])


if __name__ == '__main__':
    unittest.main()
