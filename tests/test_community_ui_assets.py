"""Community sprite, localization and input wiring regression guards."""
from pathlib import Path
import re
root = Path("Client PSVitaAlive")
coords = (root / "include/ui/skin_atlas_coords.hpp").read_text(encoding="utf-8")
gen = (root / "tools/build_skin_assets.py").read_text(encoding="utf-8")
src = (root / "source/ui/full_catalog_screen.cpp").read_text(encoding="utf-8")
net = (root / "source/network/community_preview.cpp").read_text(encoding="utf-8")
controls = coords.split("namespace controls_atlas {",1)[1]
assert "width = 256, height = 256" in controls
for name in ("star","star_outline","comment","reply","send","edit","chevron"):
    symbol = "icon_community_" + name
    assert re.search(r"constexpr Sprite "+symbol+r" = \{", controls)
    assert "I('"+symbol+"'," in gen
    if name != "reply":
        assert symbol in src
screen = src.split("void FullCatalogScreen::drawCommunity(){",1)[1].split("void FullCatalogScreen::drawDetailPanel(",1)[0]
for value in ("ctrl_circle_classic","ctrl_square_classic","ctrl_triangle_classic","skin::action","COMM_HINT_NAV","drawImage(communityIcon_", "icon_package","Atlas::Controls","COMM_VOTES"):
    assert value in screen, value
assert '"O Back"' not in screen
assert "communityTouchMoved_" in src
assert 'markKeep(communityIcon_,"app")' in src
assert 'expected405=' in net
assert "COMM_STATUS_TLS" in net
keys=set(re.findall(r'\bCOMM_[A-Z_]+\b', screen+net))
keys.update(("COMM_DETAIL_HINT","COMM_HEADER_HINT","COMM_DRAFT"))
for language in ("en","es","fr","de","it","pt-BR","pt-PT","ru"):
    data = (root / "assets/lang" / (language+".lang")).read_text(encoding="utf-8")
    for key in keys:
        assert len(re.findall(r"^"+key+r"=.+$", data, re.M))==1,(language,key)
print("Community UI sprites, shared image and localized controls validated")
