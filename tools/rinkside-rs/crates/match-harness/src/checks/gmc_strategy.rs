//! GM Connected team strategies. A game's start loads both teams' strategies from teamstrategy/list. A GM's
//! "Build an AI File" upload (teambyaisettings/update) also carries the screen's own `name`,
//! `iscustomstrategyvalid` and `iscpugameAllowed`; listed with them, the game failed to read the reply,
//! retried three times and showed "server not available (error: reply)", so no game with that team could start
//! (prod league 2026-12-12, reproduced on the rig).

use super::gmc::{arr, int, template, Gm};
use crate::check::{Check, Ctx};
use crate::util::R;
use crate::{ensure, eq};
use serde_json::json;

pub fn checks() -> Vec<Check> {
    vec![Check { name: "gmc.strategy_list_game_fields", run: strategy_list_game_fields, covers: &[] }]
}

pub const NOT_BLACK_BOX: &[(&str, &str)] = &[];

const SCREEN_ONLY: [&str; 3] = ["name", "iscustomstrategyvalid", "iscpugameAllowed"];

fn strategy_list_game_fields(c: &Ctx) -> R {
    let g = Gm::start(c, &template())?;
    let u = g.user("user_7")?;
    let l = g.create(&u, "L", 0)?;
    let body = json!({"teamId": 0, "competitionId": l, "iscustomstrategyvalid": 1, "iscpugameAllowed": 0,
                      "name": "Mine", "defense": 5, "oz_forecheck": 2});
    g.lg(&u, l, "team/0/teambyaisettings/update", Some(body))?;
    let listed = arr(&g.lg(&u, l, "teamstrategy/list", Some(json!({"listTeamId": [0, 1]})))?["teamstrategy"]);
    eq!(listed.len(), 2);
    for s in &listed {
        for k in SCREEN_ONLY {
            ensure!(s.get(k).is_none(), "teamstrategy/list must not carry the Build an AI screen's {k}: {s}");
        }
    }
    let mine = listed.iter().find(|s| int(&s["teamId"]) == 0).cloned().unwrap_or_default();
    eq!((int(&mine["defense"]), int(&mine["oz_forecheck"])), (5, 2), "the saved strategy is still what the list serves");
    let info = g.lg(&u, l, "team/0/teambyaisettings/info", None)?;
    eq!((info["name"].clone(), int(&info["iscustomstrategyvalid"])), (json!("Mine"), 1), "the screen still gets them back");
    Ok(())
}
