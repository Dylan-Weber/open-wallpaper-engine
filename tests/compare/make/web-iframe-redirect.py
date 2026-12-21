# web-iframe-redirect: Wallpaper Engine 2.9 removed iframes and page redirects from Workshop wallpapers. The page is
# dark grey with a green "page still here" bar; on the left an iframe whose document is solid bright red (srcdoc, and
# a second iframe with a file src), and a script that goes to a solid blue page (other.html) after 1.5 s with
# location.href. In 2.9 the page should stay grey with a green bar, the iframe areas empty (red must not show), and
# no blue page. Before 2.9 (and in a manual URL wallpaper) red squares show, and the picture ends up blue.
page = '''<!doctype html>
<html><head><meta charset="utf-8"><title>iframe and redirect</title>
<style>html, body { margin: 0; width: 100%%; height: 100%%; background: #333; overflow: hidden; }
#bar { position: absolute; left: 0; right: 0; bottom: 0; height: 200px; background: #0c0; }
iframe { position: absolute; top: 100px; width: 700px; height: 700px; border: 0; background: transparent; }
#a { left: 100px; } #b { left: 900px; }</style></head>
<body>
<iframe id="a" srcdoc="<body style='margin:0;background:#f00'>"></iframe>
<iframe id="b" src="red.html"></iframe>
<div id="bar"></div>
<script>setTimeout(function () { location.href = 'other.html'; }, 1500);</script>
</body></html>
'''
solid = lambda colour: '<!doctype html><html><body style="margin:0;background:%s"></body></html>\n' % colour
write('web-iframe-redirect/index.html', page)
write('web-iframe-redirect/red.html', solid('#f00'))
write('web-iframe-redirect/other.html', solid('#00f'))
write('web-iframe-redirect/project.json', {"file": "index.html", "type": "web", "title": "wpe-test 2.9 no iframes or redirects in Workshop web wallpapers"})
