"""trash_day - Trash day

Made with the Apps tab's New app wizard. Edit it, then press Reload apps.
The screen is layout.xml (InkLayout); this file says what data it shows.
"""

from shelfkit.inkservices import InkApp

app = InkApp("trash_day", title="Trash day",
             description="",
             icon="trash",
             layout="layout.xml",
             orientation="landscape")
app.config_field("street", label="Street", default="")
app.config_field("postcode", label="Postcode", default="")
app.config_field("number", label="Number", default="")
app.config_field("city", label="City", default="")


@app.data
def data(tag):
    """What layout.xml sees as `data`. Runs on every redraw: change nothing here."""
    return {
        "title": "Trash day",
        "street": tag.config.get("street", ""),
        "postcode": tag.config.get("postcode", ""),
        "number": tag.config.get("number", ""),
        "city": tag.config.get("city", ""),
    }


@app.every(hours=6)
def refresh(tag):
    """Fetch fresh data here, for example with tag.fetch_json(url), and keep
    it in tag.data. The screen is sent only if it changed."""
    pass
