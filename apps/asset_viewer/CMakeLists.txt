# A separate consumer of the renderer-independent asset importer.
ws_add_app(asset_viewer DEPENDS ws::ui ws::assets)
