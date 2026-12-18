//! EA SPORTS Hockey League's clubs (C# `Clubs.cs`): clubs (the settings as the game sends them, as
//! C#'s JSON of `ClubSettings`, see fields.rs), club_members (one club a player), club_messages
//! (invitations a club sends a player, petitions a player sends a club).

use blaze_proto::types::{ClubSettings, FindClubsRequest, MembershipStatus, MessageType};
use blaze_proto::Message;
use tokio_postgres::Row;

use super::fields;
use super::{now, Db, Error};
use crate::args;

pub const DOMAIN: u32 = 1;
pub const MAX_MEMBERS: usize = 50;
pub const MAX_GMS: usize = 10;

/// A club row: what `Clubs.ReadClub` reads (online counts are the caller's).
pub struct ClubRow {
    pub id: u32,
    pub name: String,
    pub settings: ClubSettings,
    pub tags: Vec<String>,
    pub created: u32,
    pub last_game_time: u32,
    pub last_result: String,
    pub last_oppo: u32,
    pub last_oppo_name: String,
    pub members: u32,
    pub gms: u32,
}

#[derive(Clone)]
pub struct Member {
    pub user_id: i64,
    pub name: String,
    pub club_id: u32,
    pub status: MembershipStatus,
    pub since: u32,
    pub metadata: String,
}

pub struct ClubMessageRow {
    pub id: u32,
    pub kind: MessageType,
    pub club_id: u32,
    pub club_name: String,
    pub sender_id: i64,
    pub sender_name: String,
    pub receiver_id: i64,
    pub receiver_name: String,
    pub time: u32,
}

/// What a message query may select by: fixed SQL, the values its parameters.
pub enum Messages {
    /// type, club, sender
    Sent(MessageType, u32, i64),
    /// type, club, receiver
    ToUserFromClub(MessageType, u32, i64),
    BySender(MessageType, i64),
    ByReceiver(MessageType, i64),
    ByClub(MessageType, u32),
    Id(u32),
}

const CLUB_COLUMNS: &str = "c.club_id, c.name, c.settings, c.tags, c.created, c.last_game_time, c.last_result, c.last_oppo, c.last_oppo_name, \
    (SELECT count(*) FROM club_members m WHERE m.club_id = c.club_id) AS members, \
    (SELECT count(*) FROM club_members m WHERE m.club_id = c.club_id AND m.status > 0) AS gms";
const MEMBER_COLUMNS: &str = "user_id, name, club_id, status, since, metadata";
const MESSAGE_COLUMNS: &str = "m.message_id, m.type, m.club_id, c.name, m.sender_id, m.sender_name, m.receiver_id, m.receiver_name, m.time";

/// Clubs.SettingsJson: System.Text.Json of the struct, as C# stores it.
pub fn settings_json(s: &ClubSettings) -> String {
    fields::to_json(ClubSettings::NAME, &s.to_struct()).to_string()
}

fn read_settings(json: &str) -> Result<ClubSettings, String> {
    let j: serde_json::Value = serde_json::from_str(json).map_err(|e| e.to_string())?;
    let s = fields::from_json(ClubSettings::NAME, &j)?;
    ClubSettings::from_struct(&s).map_err(|e| e.to_string())
}

fn read_club(r: &Row) -> Result<ClubRow, String> {
    Ok(ClubRow {
        id: r.get::<_, i64>(0) as u32,
        name: r.get(1),
        settings: read_settings(r.get(2))?,
        tags: r.get::<_, String>(3).split('\n').filter(|t| !t.is_empty()).map(String::from).collect(),
        created: r.get::<_, i64>(4) as u32,
        last_game_time: r.get::<_, i64>(5) as u32,
        last_result: r.get(6),
        last_oppo: r.get::<_, i64>(7) as u32,
        last_oppo_name: r.get(8),
        members: r.get::<_, i64>(9) as u32,
        gms: r.get::<_, i64>(10) as u32,
    })
}

fn read_member(r: &Row) -> Member {
    Member {
        user_id: r.get(0),
        name: r.get(1),
        club_id: r.get::<_, i64>(2) as u32,
        status: MembershipStatus(r.get(3)),
        since: r.get::<_, i64>(4) as u32,
        metadata: r.get(5),
    }
}

/// A Postgres array literal of numbers (bound as one text parameter, cast to bigint[]).
fn array(ids: impl IntoIterator<Item = i64>) -> String {
    format!("{{{}}}", ids.into_iter().map(|i| i.to_string()).collect::<Vec<_>>().join(","))
}

/// A database error or a stored club whose settings do not read.
pub enum ClubError {
    Db(Error),
    Bad(String),
}

impl From<Error> for ClubError {
    fn from(e: Error) -> ClubError {
        ClubError::Db(e)
    }
}

impl std::fmt::Display for ClubError {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match self {
            ClubError::Db(e) => write!(f, "{e}"),
            ClubError::Bad(e) => write!(f, "a stored club's settings: {e}"),
        }
    }
}

// The insert of a member (Clubs.AddMember): the row, and the petitions they sent and this
// club's invitations to them are gone. One statement, so one round trip and atomic.
const ADD_MEMBER: &str = "m AS (INSERT INTO club_members (user_id, name, club_id, status, since) \
        SELECT $1::bigint, $2, cl.id, $3::int, $4::bigint FROM cl \
        ON CONFLICT (user_id) DO UPDATE SET name = EXCLUDED.name, club_id = EXCLUDED.club_id, status = EXCLUDED.status, since = EXCLUDED.since), \
    p AS (DELETE FROM club_messages WHERE type = 1 AND sender_id = $1::bigint), \
    i AS (DELETE FROM club_messages WHERE type = 0 AND receiver_id = $1::bigint AND club_id = (SELECT id FROM cl))";

impl Db {
    /// A new club with its owner (Clubs.Create).
    pub async fn create_club(&self, name: &str, settings: &ClubSettings, tags: &[String], owner: i64, owner_name: &str) -> Result<u32, Error> {
        let sql = format!("WITH cl AS (INSERT INTO clubs (name, domain_id, settings, tags, created) VALUES ($5, $6::bigint, $7, $8, $4::bigint) \
            RETURNING club_id AS id), {ADD_MEMBER} SELECT id FROM cl");
        let rows = self.rows(&sql, &[&owner.to_string(), owner_name, &MembershipStatus::CLUBS_OWNER.0.to_string(), &now().to_string(),
            name, &DOMAIN.to_string(), &settings_json(settings), &tags.join("\n")]).await?;
        Ok(rows.first().map(|r| r.get::<_, i64>(0) as u32).unwrap_or(0))
    }

    pub async fn add_member(&self, club: u32, user: i64, name: &str) -> Result<(), Error> {
        let sql = format!("WITH cl AS (SELECT $5::bigint AS id), {ADD_MEMBER} SELECT 1");
        self.exec(&sql, &[&user.to_string(), name, &MembershipStatus::CLUBS_MEMBER.0.to_string(), &now().to_string(), &club.to_string()]).await
    }

    pub async fn name_taken(&self, name: &str, except: u32) -> Result<bool, Error> {
        Ok(!self.rows("SELECT 1 FROM clubs WHERE lower(name) = lower($1) AND club_id <> $2::bigint", &[name, &except.to_string()]).await?.is_empty())
    }

    pub async fn club(&self, id: u32) -> Result<Option<ClubRow>, ClubError> {
        let rows = self.rows(&format!("SELECT {CLUB_COLUMNS} FROM clubs c WHERE c.club_id = $1::bigint"), &[&id.to_string()]).await?;
        rows.first().map(read_club).transpose().map_err(ClubError::Bad)
    }

    pub async fn clubs(&self, ids: &[u32]) -> Result<Vec<ClubRow>, ClubError> {
        let rows = self.rows(&format!("SELECT {CLUB_COLUMNS} FROM clubs c WHERE c.club_id = ANY($1::bigint[]) ORDER BY c.name"),
            &[&array(ids.iter().map(|i| *i as i64))]).await?;
        rows.iter().map(read_club).collect::<Result<_, _>>().map_err(ClubError::Bad)
    }

    /// Find Club's database part (Clubs.Find): name, club and member filters, the order. The
    /// rest of the filters are the caller's, on the rows.
    pub async fn find_clubs(&self, f: &FindClubsRequest) -> Result<Vec<ClubRow>, ClubError> {
        let mut wh = vec!["TRUE".to_string()];
        let mut args: Vec<String> = Vec::new();
        if let Some(name) = f.name.as_deref().map(str::trim).filter(|n| !n.is_empty()) {
            args.push(format!("%{}%", name.replace('%', "").replace('_', "\\_")));
            wh.push(format!("c.name ILIKE ${}", args.len()));
        }
        if let Some(ids) = f.club_filter_list.as_ref().filter(|l| !l.is_empty()) {
            args.push(array(ids.iter().map(|i| *i as i64)));
            wh.push(format!("c.club_id = ANY(${}::bigint[])", args.len()));
        }
        if let Some(users) = f.member_filter_list.as_ref().filter(|l| !l.is_empty()) {
            args.push(array(users.iter().copied()));
            wh.push(format!("c.club_id IN (SELECT club_id FROM club_members WHERE user_id = ANY(${}::bigint[]))", args.len()));
        }
        let order = match f.clubs_order.0 {
            2 => "c.created DESC",
            3 => "members DESC",
            _ => "c.name",
        };
        let sql = format!("SELECT {CLUB_COLUMNS} FROM clubs c WHERE {} ORDER BY {order}", wh.join(" AND "));
        let args: Vec<&str> = args.iter().map(String::as_str).collect();
        let rows = self.rows(&sql, &args).await?;
        rows.iter().map(read_club).collect::<Result<_, _>>().map_err(ClubError::Bad)
    }

    pub async fn update_club_settings(&self, club: u32, settings: &ClubSettings, tags: Option<&[String]>) -> Result<(), Error> {
        match tags {
            Some(t) => self.exec("UPDATE clubs SET settings = $1, tags = $2 WHERE club_id = $3::bigint",
                &[&settings_json(settings), &t.join("\n"), &club.to_string()]).await,
            None => self.exec("UPDATE clubs SET settings = $1 WHERE club_id = $2::bigint", &[&settings_json(settings), &club.to_string()]).await,
        }
    }

    pub async fn rename_club(&self, club: u32, name: &str) -> Result<(), Error> {
        self.exec("UPDATE clubs SET name = $1 WHERE club_id = $2::bigint", &[name, &club.to_string()]).await
    }

    pub async fn disband_club(&self, club: u32) -> Result<(), Error> {
        self.exec("WITH m AS (DELETE FROM club_members WHERE club_id = $1::bigint), s AS (DELETE FROM club_messages WHERE club_id = $1::bigint) \
                   DELETE FROM clubs WHERE club_id = $1::bigint", &[&club.to_string()]).await
    }

    pub async fn club_counts(&self) -> Result<(u32, u32), Error> {
        let r = self.rows("SELECT (SELECT count(*) FROM clubs), (SELECT count(*) FROM club_members)", &[]).await?;
        Ok(r.first().map(|r| (r.get::<_, i64>(0) as u32, r.get::<_, i64>(1) as u32)).unwrap_or_default())
    }

    /// A finished club game on the club's record and as its last game (Clubs.RecordGame).
    pub async fn record_club_game(&self, club: u32, result: &str, oppo: u32, oppo_name: &str) -> Result<(), Error> {
        if club == 0 {
            return Ok(());
        }
        // The column is one of three fixed names.
        let column = match result { "W" => "wins", "OTL" => "otl", _ => "losses" };
        self.exec(&format!("UPDATE clubs SET {column} = {column} + 1, last_game_time = $1::bigint, last_result = $2, last_oppo = $3::bigint, \
                            last_oppo_name = $4 WHERE club_id = $5::bigint"), args![now(), result, oppo, oppo_name, club]).await
    }

    /// Every club, best first: points (2 a win, 1 an overtime loss), then wins, then the oldest
    /// (Clubs.Standings): (id, name, wins, losses, otl).
    pub async fn club_standings(&self) -> Result<Vec<(u32, String, i32, i32, i32)>, Error> {
        let r = self.rows("SELECT club_id, name, wins, losses, otl FROM clubs ORDER BY 2 * wins + otl DESC, wins DESC, club_id", &[]).await?;
        Ok(r.iter().map(|r| (r.get::<_, i64>(0) as u32, r.get(1), r.get(2), r.get(3), r.get(4))).collect())
    }

    // ---- members ----

    pub async fn member_of(&self, user: i64) -> Result<Option<Member>, Error> {
        let r = self.rows(&format!("SELECT {MEMBER_COLUMNS} FROM club_members WHERE user_id = $1::bigint"), &[&user.to_string()]).await?;
        Ok(r.first().map(read_member))
    }

    pub async fn members(&self, club: u32) -> Result<Vec<Member>, Error> {
        let r = self.rows(&format!("SELECT {MEMBER_COLUMNS} FROM club_members WHERE club_id = $1::bigint ORDER BY status DESC, since"),
            &[&club.to_string()]).await?;
        Ok(r.iter().map(read_member).collect())
    }

    pub async fn members_of(&self, users: &[i64]) -> Result<Vec<Member>, Error> {
        let r = self.rows(&format!("SELECT {MEMBER_COLUMNS} FROM club_members WHERE user_id = ANY($1::bigint[])"),
            &[&array(users.iter().copied())]).await?;
        Ok(r.iter().map(read_member).collect())
    }

    pub async fn remove_member(&self, club: u32, user: i64) -> Result<(), Error> {
        self.exec("DELETE FROM club_members WHERE user_id = $1::bigint AND club_id = $2::bigint", &[&user.to_string(), &club.to_string()]).await
    }

    pub async fn set_member_status(&self, club: u32, user: i64, status: MembershipStatus) -> Result<(), Error> {
        self.exec("UPDATE club_members SET status = $1::int WHERE user_id = $2::bigint AND club_id = $3::bigint",
            &[&status.0.to_string(), &user.to_string(), &club.to_string()]).await
    }

    /// The member's metadata, as C#'s JSON of a sorted string map.
    pub async fn set_member_metadata(&self, user: i64, metadata: &[(String, String)]) -> Result<(), Error> {
        let mut sorted: Vec<_> = metadata.to_vec();
        sorted.sort();
        let json = serde_json::Value::Object(sorted.into_iter().map(|(k, v)| (k, serde_json::Value::String(v))).collect()).to_string();
        self.exec("UPDATE club_members SET metadata = $1 WHERE user_id = $2::bigint", &[&json, &user.to_string()]).await
    }

    /// A player signing in under a new name (the id stays): their membership and messages show it.
    pub async fn club_renamed(&self, user: i64, name: &str) -> Result<(), Error> {
        let u = user.to_string();
        self.exec("UPDATE club_members SET name = $1 WHERE user_id = $2::bigint AND name <> $1", &[name, &u]).await?;
        self.exec("UPDATE club_messages SET sender_name = $1 WHERE sender_id = $2::bigint AND sender_name <> $1", &[name, &u]).await?;
        self.exec("UPDATE club_messages SET receiver_name = $1 WHERE receiver_id = $2::bigint AND receiver_name <> $1", &[name, &u]).await
    }

    // ---- invitations and petitions ----

    pub async fn club_messages(&self, by: Messages) -> Result<Vec<ClubMessageRow>, Error> {
        let (wh, args): (&str, Vec<String>) = match by {
            Messages::Sent(t, c, u) => ("m.type = $1::int AND m.club_id = $2::bigint AND m.sender_id = $3::bigint", vec![t.0.to_string(), c.to_string(), u.to_string()]),
            Messages::ToUserFromClub(t, c, u) => ("m.type = $1::int AND m.club_id = $2::bigint AND m.receiver_id = $3::bigint", vec![t.0.to_string(), c.to_string(), u.to_string()]),
            Messages::BySender(t, u) => ("m.type = $1::int AND m.sender_id = $2::bigint", vec![t.0.to_string(), u.to_string()]),
            Messages::ByReceiver(t, u) => ("m.type = $1::int AND m.receiver_id = $2::bigint", vec![t.0.to_string(), u.to_string()]),
            Messages::ByClub(t, c) => ("m.type = $1::int AND m.club_id = $2::bigint", vec![t.0.to_string(), c.to_string()]),
            Messages::Id(i) => ("m.message_id = $1::bigint", vec![i.to_string()]),
        };
        let sql = format!("SELECT {MESSAGE_COLUMNS} FROM club_messages m LEFT JOIN clubs c ON c.club_id = m.club_id WHERE {wh} ORDER BY m.time DESC");
        let args: Vec<&str> = args.iter().map(String::as_str).collect();
        let rows = self.rows(&sql, &args).await?;
        Ok(rows.iter().map(|r| ClubMessageRow {
            id: r.get::<_, i64>(0) as u32,
            kind: MessageType(r.get(1)),
            club_id: r.get::<_, i64>(2) as u32,
            club_name: r.get::<_, Option<String>>(3).unwrap_or_default(),
            sender_id: r.get(4),
            sender_name: r.get(5),
            receiver_id: r.get(6),
            receiver_name: r.get(7),
            time: r.get::<_, i64>(8) as u32,
        }).collect())
    }

    pub async fn send_club_message(&self, kind: MessageType, club: u32, sender: i64, sender_name: &str, receiver: i64, receiver_name: &str) -> Result<u32, Error> {
        let r = self.rows("INSERT INTO club_messages (type, club_id, sender_id, sender_name, receiver_id, receiver_name, time) \
                           VALUES ($1::int, $2::bigint, $3::bigint, $4, $5::bigint, $6, $7::bigint) RETURNING message_id",
            &[&kind.0.to_string(), &club.to_string(), &sender.to_string(), sender_name, &receiver.to_string(), receiver_name, &now().to_string()]).await?;
        Ok(r.first().map(|r| r.get::<_, i64>(0) as u32).unwrap_or(0))
    }

    pub async fn delete_club_message(&self, id: u32) -> Result<(), Error> {
        self.exec("DELETE FROM club_messages WHERE message_id = $1::bigint", &[&id.to_string()]).await
    }
}
