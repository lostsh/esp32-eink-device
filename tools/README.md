# Maps for the device

`make_map.py` makes an offline map on your computer: one `.mbtiles` file per area, in grays made for the e-paper screen.

## Use

1. Install [uv](https://docs.astral.sh/uv/getting-started/installation/). It fetches Python and the libraries by itself.
2. From the folder of the project, make a map:

   ```sh
   # 8 km around a point (latitude,longitude), French IGN map
   uv run tools/make_map.py --around 45.9237,6.8694 --radius 8 -o chamonix.mbtiles

   # 2 km on each side of a route, from a GPX file of any site
   uv run tools/make_map.py --route tour.gpx --margin 2 -o tour.mbtiles

   # The same with OpenStreetMap, for any country
   uv run tools/make_map.py --route tour.gpx --margin 2 --source osm -o tour-osm.mbtiles
   ```

3. Copy the `.mbtiles` file into the `maps` folder of the SD card, and your routes into `routes`.
4. On the device: GPS > Hike > Menu > Map.

If the download stops, run the same command again: it goes on where it was. `--preview look` also writes `look-13.png` to
`look-16.png`, to see the map as on the screen. `--help` lists the other options.

## Sizes

| Area | Tiles | File, about |
|---|---|---|
| 8 km around a point | 1,600 | 12 MB |
| 15 km | 5,500 | 41 MB |
| 25 km | 14,900 | 111 MB |

These are estimates printed by the script before it starts. A 5 km map took less than a minute to make.
Prefer several maps under 500 MB to a very large one: the device reads them faster.

## Other sources

- `--osm-file map.osm`: a file from the Export button of [openstreetmap.org](https://www.openstreetmap.org/export).
- `--from file`: converts a `.mbtiles`, `.gpkg` or `.pmtiles` file made of pictures in Web Mercator. Vector maps and
  Lambert 93 are refused, with an explanation.

The script never downloads the pictures of `tile.openstreetmap.org`: their
[policy](https://operations.osmfoundation.org/policies/tiles/) forbids offline use. It draws the map from the data.

## If something goes wrong

- "does not answer correctly": the server is busy. Run the same command again later, nothing is lost.
- Blank map with the IGN: it only covers France. Use `--source osm`.
- "Which area?": add `--around`, `--route` or `--bbox`.

## Credits

The credits are written in the file and shown by the device: keep them if you share a map.

- Plan IGN: © IGN.
- Map data, huts and water: © OpenStreetMap contributors, [ODbL](https://www.openstreetmap.org/copyright), through Overpass.
- Huts: [refuges.info](https://www.refuges.info), CC BY-SA 2.0.
- Contour lines of the OpenStreetMap maps: Mapzen terrain tiles, from SRTM and GMTED2010 (USGS) and from EU-DEM, produced
  using Copernicus data and information funded by the European Union.

Check of the script, without a network: `uv run --with-requirements tools/make_map.py tools/test_make_map.py`
