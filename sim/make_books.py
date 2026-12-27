#!/usr/bin/env python3
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the reader's test books in sim/sd/books: valid, damaged and hostile.

Public domain texts (Flaubert, Hugo, Verne) or written for the occasion. In French, to test hyphenation and accents.
"""
import os
import random
import shutil
import struct
import sys
import zipfile

import make_hike
import make_maps

OUT = sys.argv[1] if len(sys.argv) > 1 else "sim/sd/books"

FLAUBERT = [
    "Pendant un demi-siècle, les bourgeoises de Pont-l’Évêque envièrent à M<sup>me</sup> Aubain sa servante Félicité.",
    "Pour cent francs par an, elle faisait la cuisine et le ménage, cousait, lavait, repassait, savait brider un cheval, "
    "engraisser les volailles, battre le beurre, et resta fidèle à sa maîtresse, — qui cependant n’était pas une personne agréable.",
    "Elle avait épousé un beau garçon sans fortune, mort au commencement de 1809, en lui laissant deux enfants très jeunes "
    "avec une quantité de dettes. Alors elle vendit ses immeubles, sauf la ferme de Toucques et la ferme de Geffosses, dont les "
    "rentes montaient à 5&nbsp;000 francs tout au plus, et elle quitta sa maison de Saint-Melaine pour en habiter une autre moins "
    "dispendieuse, ayant appartenu à ses ancêtres et placée derrière les halles.",
    "Cette maison, revêtue d’ardoises, se trouvait entre un passage et une ruelle aboutissant à la rivière. Elle avait "
    "intérieurement des différences de niveau qui faisaient trébucher. Un vestibule étroit séparait la cuisine de la <i>salle</i> "
    "où M<sup>me</sup> Aubain se tenait tout le long du jour, assise près de la croisée dans un fauteuil de paille.",
    "Elle se levait dès l’aube, pour ne pas manquer la messe, et travaillait jusqu’au soir sans interruption&#160;; puis, le dîner "
    "étant fini, la vaisselle en ordre et la porte bien close, elle enfouissait la bûche sous les cendres et s’endormait devant "
    "l’âtre, son rosaire à la main.",
]
VERNE = [
    "L’année 1866 fut marquée par un événement bizarre, un phénomène inexpliqué et inexplicable que personne n’a sans doute oublié.",
    "En effet, depuis quelque temps, plusieurs navires s’étaient rencontrés sur mer avec «&nbsp;une chose énorme&nbsp;», un objet "
    "long, fusiforme, parfois phosphorescent, infiniment plus vaste et plus rapide qu’une baleine.",
    "Le 20 juillet 1866, le steamer <em>Governor-Higginson</em>, de <em>Calcutta and Burnach steam navigation Company</em>, avait "
    "rencontré cette masse mouvante à cinq milles dans l’est des côtes de l’Australie.",
]
DIALOGUE = [
    "—&nbsp;Vous partez déjà&nbsp;? demanda-t-elle.",
    "— Il le faut bien ! Le bateau n’attend pas, et l’anticonstitutionnellement célèbre capitaine non plus.",
    "—&#8239;Alors… bon voyage&#8239;!",
]


def page(title, body, head=""):
    return (f'<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE html [<!ENTITY rire "ha > ha">]>\n'
            f'<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><head><title>{title}</title>'
            f'<style>p {{ color: red; content: "</p>" }}</style>{head}</head><body>{body}</body></html>')


def paragraphs(texts):
    return "\n".join(f"<p>{t}</p>" for t in texts)


CONTAINER = ('<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
             '<rootfile full-path="OEBPS/livre.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')


def epub(name, chapters, title="Livre", author="Auteur", language="fr", nav=None, ncx=None, extra=(), method=zipfile.ZIP_DEFLATED,
         spine=None, comment=b""):
    """chapters: list of (path in the archive, reference in the OPF, contents)."""
    path = os.path.join(OUT, name)
    with zipfile.ZipFile(path, "w", method) as z:
        z.writestr("mimetype", "application/epub+zip", zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", CONTAINER)
        items = "".join(f'<item id="c{i}" href="{ref}" media-type="application/xhtml+xml"/>' for i, (_, ref, _) in enumerate(chapters))
        if nav:
            items += '<item id="nav" href="nav.xhtml" properties="nav" media-type="application/xhtml+xml"/>'
            z.writestr("OEBPS/nav.xhtml", nav)
        if ncx:
            items += '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>'
            z.writestr("OEBPS/toc.ncx", ncx)
        refs = spine or "".join(f'<itemref idref="c{i}"/>' for i in range(len(chapters)))
        z.writestr("OEBPS/livre.opf",
                   '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0">'
                   f'<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>{title}</dc:title><dc:creator>{author}</dc:creator>'
                   f'<dc:language>{language}</dc:language></metadata><manifest>{items}</manifest><spine toc="ncx">{refs}</spine></package>')
        for file, _, content in chapters:
            z.writestr("OEBPS/" + file, content)
        for file, content, how in extra:
            z.writestr(file, content, how)
        z.comment = comment
    return path


def complete():
    first = page("I", '<h1 id="un">Un cœur simple</h1><h2>I</h2>' + paragraphs(FLAUBERT))
    second = page("II", '<section><h1 id="deux">Vingt mille lieues sous les mers</h1><h3 id="s1">Un écueil fuyant</h3>' + paragraphs(VERNE)
                  + "<p>&#160;</p>" + paragraphs(DIALOGUE) + "<hr/>" + paragraphs(FLAUBERT[2:4]) + "<p>* * *</p>"
                  + f'<h3 id="s2">Le pour et le contre</h3>{paragraphs(VERNE * 3)}</section>')
    third = page("III", '<h1>Formes diverses</h1><p class="calibre-italique">Une épigraphe entière en italique.</p>'
                 "<blockquote><p>Une citation un peu longue, qui doit être en retrait des deux côtés pour se distinguer du reste.</p></blockquote>"
                 "<p>Trois choses&nbsp;:</p><ul><li>du pain&nbsp;;</li><li><p>du beurre salé, acheté le matin même au marché couvert "
                 "de la ville&nbsp;;</p></li><li>du sel.</li></ul><ol><li>Premier</li><li>Second</li></ol>"
                 "<p>Demain, dès l’aube, à l’heure où blanchit la campagne,<br/>Je partirai. Vois-tu, je sais que tu m’attends.<br/>"
                 "J’irai par la forêt, j’irai par la montagne.<br/>Je ne puis demeurer loin de toi plus longtemps.</p>"
                 "<p><b>Gras</b>, <i>italique</i>, <strong><em>les deux</em></strong>, <span class=\"it-alic ital\">par classe</span>, "
                 "note<sup>12</sup>. &OElig;uvre, na&iuml;ve, &laquo;&nbsp;guillemets&nbsp;&raquo;, 3&nbsp;&lt;&nbsp;4 &amp; &rire; &abc; "
                 "e&#x301;te&#x301;, ﬁn, co&shy;or&shy;di&shy;na&shy;tion.</p><script>if (a < b) document.write('</p>caché');</script>"
                 "<svg><title>caché</title><text>caché</text></svg><p>Fin.</p>" + paragraphs(FLAUBERT * 2))
    cover = page("Couverture", '<div><img src="couverture.jpg" alt=""/></div>')
    nav = page("Table", '<nav epub:type="toc"><h1>Table</h1><ol><li><a href="texte/ch1.xhtml#un">Un cœur simple</a></li>'
               '<li><a href="texte/ch2.xhtml">Vingt mille lieues <i>sous les mers</i></a><ol><li><a href="texte/ch2.xhtml#s1">Un écueil fuyant</a></li>'
               '<li><a href="texte/ch2.xhtml#s2">Le pour et le contre</a></li></ol></li><li><a href="texte/../texte/ch3.xhtml">Formes diverses</a></li>'
               '<li><a href="absent.xhtml">Absent</a></li></ol></nav><nav epub:type="landmarks"><ol><li><a href="texte/ch1.xhtml">Repère</a></li></ol></nav>')
    return epub("complet.epub", [("texte/couv.xhtml", "texte/couv.xhtml", cover), ("texte/ch1.xhtml", "texte/ch1.xhtml", first),
                                 ("texte/ch2.xhtml", "texte/ch2.xhtml", second), ("texte/ch3.xhtml", "texte/ch3.xhtml", third)],
                title="Trois textes &amp; quelques formes", author="Gustave Flaubert, Jules Verne", nav=nav,
                extra=[("OEBPS/texte/couverture.jpg", os.urandom(3000), zipfile.ZIP_STORED)])


def old_style():
    chapters = [(f"Chapitre {i}.xhtml", f"chapitre%20{i}.xhtml", page(str(i), f"<h2>Chapter {i}</h2>" + paragraphs(
        ["It was a bright cold day in the harbour, and the extraordinarily picturesque lighthouse was striking thirteen."] * 12)))
        for i in range(1, 6)]
    points = "".join(f'<navPoint id="n{i}"><navLabel><text>Chapter {i}</text></navLabel><content src="Chapitre%20{i}.xhtml"/></navPoint>'
                     for i in range(1, 6))
    ncx = f'<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><docTitle><text>Non</text></docTitle><navMap>{points}</navMap></ncx>'
    epub("Anglais - epub2.epub", chapters, title="The Lighthouse", language="en", ncx=ncx, method=zipfile.ZIP_STORED, comment=b"x" * 9000)


def hostile(source):
    data = open(source, "rb").read()

    def raw(name, content):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(content)

    raw("tronque.epub", data[: len(data) * 2 // 3])
    raw("vide.epub", b"")
    raw("pas-un-zip.epub", b"Bonjour, je ne suis pas une archive. " * 500)
    # Bytes changed in the middle of the second chapter only.
    info = zipfile.ZipFile(source).getinfo("OEBPS/texte/ch2.xhtml")
    broken = bytearray(data)
    at = info.header_offset + 30 + len(info.filename) + info.compress_size // 2
    broken[at : at + 40] = bytes(random.Random(1).randrange(256) for _ in range(40))
    raw("abime.epub", bytes(broken))

    one = [("a.xhtml", "a.xhtml", page("a", paragraphs(FLAUBERT)))]
    epub("drm.epub", one, extra=[("META-INF/encryption.xml", '<encryption xmlns:enc="x"><enc:EncryptedData><enc:EncryptionMethod '
                                  'Algorithm="http://www.w3.org/2001/04/xmlenc#aes128-cbc"/></enc:EncryptedData></encryption>', zipfile.ZIP_DEFLATED)])
    epub("police-brouillee.epub", one, extra=[("META-INF/encryption.xml", '<encryption xmlns:enc="x"><enc:EncryptedData><enc:EncryptionMethod '
                                               'Algorithm="http://www.idpf.org/2008/embedding"/></enc:EncryptedData></encryption>', zipfile.ZIP_DEFLATED)])
    epub("sans-chapitre.epub", one, spine='<itemref idref="absent"/>')
    epub("que-des-images.epub", [(f"{i}.xhtml", f"{i}.xhtml", page("", '<img src="a.png"/>')) for i in range(30)])

    mega = 1024 * 1024
    epub("bombe.epub", [("a.xhtml", "a.xhtml", "<p>" + " " * (60 * mega)), ("b.xhtml", "b.xhtml", "<p>" + "a" * (40 * mega)),
                        ("c.xhtml", "c.xhtml", "<p " + "x" * (30 * mega)), ("d.xhtml", "d.xhtml", "<p>Fin de la bombe.</p>")])
    epub("profond.epub", [("a.xhtml", "a.xhtml", "<body>" + '<div><blockquote><ul><li><i><b><span class="ital"><sup>' * 100000 + "Au fond"
                           + "</sup></span></b></i></li></ul></blockquote></div>" * 100000 + "<p>Remonté.</p>")])
    entries = "".join(f'<li><a href="a.xhtml#x{i}">Entrée {i} {"très longue " * 40}</a></li>' for i in range(20000))
    epub("table-enorme.epub", [("a.xhtml", "a.xhtml", page("a", "".join(f'<p id="x{i}">Mot {i}.</p>' for i in range(20000))))],
         nav=page("", f'<nav epub:type="toc"><ol>{entries}</ol></nav>'))
    # A lying ZIP directory: absurd sizes and positions.
    lying = bytearray(open(os.path.join(OUT, "drm.epub"), "rb").read())
    end = lying.rfind(b"PK\x05\x06")
    struct.pack_into("<HHII", lying, end + 8, 0xFFFF, 0xFFFF, 0xFFFFFFF0, 0x10)
    raw("repertoire-faux.epub", bytes(lying))


def big():
    rng = random.Random(2)
    pool = FLAUBERT + VERNE + DIALOGUE
    body = []
    size = 0
    while size < 5 * 1024 * 1024:
        text = " ".join(rng.choice(pool) for _ in range(rng.randrange(1, 4)))
        if len(body) % 400 == 0:
            text = f'</p><h2 id="p{len(body)}">Partie {len(body) // 400 + 1}</h2><p>' + text
        body.append(text)
        size += len(text.encode())
    parts = "".join(f'<li><a href="a.xhtml#p{i}">Partie {i // 400 + 1}</a></li>' for i in range(0, len(body), 400))
    epub("enorme.epub", [("a.xhtml", "a.xhtml", page("a", paragraphs(body)))], title="Un seul chapitre de 5 Mo",
         nav=page("", f'<nav epub:type="toc"><ol>{parts}</ol></nav>'))
    epub("un-seul-paragraphe.epub", [("a.xhtml", "a.xhtml", page("a", "<p>" + " ".join(body[1:400]) + "</p>"))])
    photo = rng.randbytes(1024 * 1024)
    epub("lourd.epub", [(f"{i}.xhtml", f"{i}.xhtml", page("", f"<h1>Chapitre {i}</h1>" + paragraphs(FLAUBERT))) for i in range(40)],
         title="Livre de 50 Mo", extra=[(f"OEBPS/photo{i}.jpg", photo, zipfile.ZIP_STORED) for i in range(50)])


def texts():
    import html
    import re
    plain = [re.sub(r"<[^>]*>", "", html.unescape(t)) for t in FLAUBERT + DIALOGUE + VERNE]

    def write(name, content, encoding="utf-8"):
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(content.encode(encoding, "replace"))

    import textwrap
    write("notes.txt", "\n".join(plain))
    write("latin1.txt", "\r\n".join(plain), "cp1252")
    write("gutenberg.txt", "\n\n".join("\n".join(textwrap.wrap(t.replace("\u00a0", " "), 72)) for t in plain * 6))
    write("utf16.txt", "\n".join(plain), "utf-16")
    write("long.txt", "\n".join(plain * 1200))
    write("sans-espace.txt", "é" * 400000)


if __name__ == "__main__":
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(OUT)
    source = complete()
    old_style()
    hostile(source)
    big()
    texts()
    make_maps.main()
    make_hike.main()
