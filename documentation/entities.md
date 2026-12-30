# Entities

**Status:** describes what shipped in milestone 1, story 7.

A type is `core.<name>`, `site.<name>`, or `<module>.<name>`. The name part
may hold letters, digits and underscore, and a hyphen that is neither first
nor last (`core.template-kind`); the part before the dot has no hyphen. It is
content or configuration, and its fields hold one value or many, each of a
logical type (`GDEFCORE_Field::type`): text (the default), integer, decimal
(with a scale), float, boolean, date, date-time or reference. A field may ask
the store to index it (`GDEFCORE_Field::indexed`, a hint that changes no
answer). The built-in types are
`core.entity_type` and `core.changeset`.

Since story S6b an entity is the storage port's (defiant-storage `model.h`):
the port keeps the entity record, the append-only revisions, the trees of
each language, the current tables a query reads and the draft. Core keeps
beside it, as system records (non-revisioned, written in the changeset's own
port write): each type's declaration (namespace `core.type`, format
`defiant-core-type/1`: the kind, the type's public id and version, and each
field's shape, type, scale, index hint and constraints), and as counters the
config epoch (`core.epoch`) and each entity's version (`core.v:<public id>`).
The port's own declaration of the type is the fields' shape; a personal
field is a `PERSONAL` text field: its value is the sealed text with its
subject's public id beside it, and each version of it has a blind-index row
(story S6c, subjects.md). Every personal field names its subject source: a
sibling reference, else the entity's own subject, which a type declared with
`GDEFCORE_TYPE_SUBJECTS` keeps with each entity (the record
`core.subject/<public id>`, and the type record's `subjects 1` line; story S7).
A field cannot become personal, or stop being, in place (a conversion is
AD-15's). A value is stored as its type's
value and read back as its canonical text: an integer `7` however it was
written, a decimal of scale 2 `1.50`, a boolean `true` or `false`, a date
`2026-10-19`, a date-time `2026-10-19T08:30:00Z` (`.mmm` with milliseconds),
a reference a canonical public id. A value that is not one of its type, and a
text holding a NUL byte, are refused at staging.

No function in this document checks a permission (SPEC decision 7): each runs
at the trust of its caller, and the path in front of it asks `gdefcore_access_can()`
(access.md). The one exception is the template check that apply still makes for a
changeset that has a request, which story A8 retires. `gdefcore_entity_values()`
and `gdefcore_entity_revision_values()` are the unfiltered previews; a principal
reads through `gdefcore_access_read()` and `gdefcore_access_revision_values()`.

## References and their targets

A reference names the types it may refer to (`GDEFCORE_Field::targets`, 1 to
8 machine names). Two kinds of reference name none: a personal one, and one a
personal field names as its subject (retired personal fields included), which
holds a subject id. A declaration that gets this wrong is
`GDEFCORE_ERR_INVALID` (more than 8 targets: `GDEFCORE_ERR_LIMIT`).

- **Targets exist.** Each is a type defined already or in the same changeset,
  the type itself included. `core.entity_type` and `core.changeset` are never
  targets. `core.account` and `core.file` are ordinary targets, but they are
  made lazily: `core.account` by the account operations
  (`gdefcore_account_bind()`, `gdefcore_account_create()`,
  `gdefcore_account_login()`), `core.file` by `gdefcore_upload_declare()`
  (which staging an upload calls). Until then a declaration that names one is
  refused like any undefined target.
- **Values fit.** Each current and draft value of such a field, in every
  language and group item, of a record that is not deleted, is the public id
  of a record or reserved id of a listed type. The storage port checks this
  before a write commits; `gdefcore_changeset_apply()` reports it in
  `gdefcore_changeset_refusal()`. A migration step's values are checked when
  the migration commits, which refuses without text.
- **Liveness is not checked.** An unpublished, unsaved or deleted target is
  accepted, and deleting a target never fails or edits what refers to it.
- **Narrowing** a list is refused while a value or draft still points outside
  it. Widening is always allowed.

`gdefcore_type_tree_field()` reports how many targets a field has, and
`gdefcore_type_tree_field_target()` each of them, in byte order.

## Languages

An entity is one record in every language. Its **source language** is the one
its first revision was written in. A field declared
`GDEFCORE_Field::translatable` has a value in each language over that one
record; a `many` field or group declared `GDEFCORE_Field::per_language` has a
list of its own in each language, which may be empty; every other value, and
the items and their order, are **shared**, and are read the same in every
language, also in one that holds nothing of the entity. A shared value or a
shared item is changed by saving the source language: a tree or a flat save of
another language that changes one, or adds a shared item, is refused with a
reason naming the field. It may restate a shared value or leave it out.
Required shared and translatable values are required of the source language
only; a required field inside a per-language list is required in every
language's list. `gdefcore_entity_source_language()` says which language is
the source: the one a changeset has staged, or else the stored one (a draft's,
where the view asks for drafts), and none for an entity not yet written.

A translatable list saved as values, with no item ids (the flat calls), is
matched to the stored items by the source's value, so translations follow
their values through removals and reorders; an edited value is a new item
with no translation. Where the values do not say which item stays (equal
values translated differently, or a personal value with translations) the
save is `GDEFCORE_ERR_INVALID`. A tree save names the ids and keeps a
translation on an edited item, which its source revision then shows as older.
A flat save of a shared translatable list in another language is refused:
it cannot say which item each value translates.

Core reads and writes every language of an entity together, so a module's
upcaster brings all the layers to one shape and one stamp per revision stays
true. Where something walks all of an entity's content (the subject export,
the count of references to an upload) it takes each shared value once, from
the source, and each translatable or per-language value once per language.

### Reading across languages

Every language tag taken by a call is well-formed or refused
(`GDEFCORE_ERR_INVALID`, nothing read), and has one spelling, RFC 5646's:
`fr-ca` and `FR-CA` are `fr-CA` (language.h). The port compares tags byte for
byte and only ever sees that spelling. Two spellings of one language in one
changeset patch are refused.

The setting `core.languages` declares a site's languages, the default first,
`en` until changed: at most 64 tags of at most 8 subtags each, stored in their
one spelling. A list that is not one is not saved, by any route, and the
refusal names the tag. A language nobody declared can still be saved.

### Saved language copies

Filtering or sorting by a translated field works the fallback chain out record
by record. While `core.language_copies` is on (its default), the storage keeps
the answer instead: for each field that is translatable and indexed and not
personal, the value each declared language's chain shows (defiant-storage
`model.md`, "Saved language copies"). Access rules, conditions, columns and
everything else still read the record, and no answer changes, only its speed.

A changeset that writes a setting says, in its own write, which chains are
wanted: those of the declared languages, none with copies off. A save keeps
every copy in its own transaction. A copy made over records already saved is
pending, and nothing reads it, until it is built: **nothing is built until the
host calls `gdefcore_language_copies_run()`**, one batch at a time, until it
says nothing remains. It owns no loop, as `gdefcore_schedule_run()` owns
none. A batch that loses to a concurrent write reports that work remains.
`gdefcore_language_copies_state()` lists each copy and whether it is ready.

#### Choosing a web request's language

`gdefcore_language_negotiate()` (negotiate.h) sets a request's language from
what the request says, before anything is read. The methods the site enables
(`core.language_methods`) are asked in order, and the first that names a
declared language, or a tag whose parent is declared, wins; when none does, the
request is shown in the default. The request is given the declared tag, never
the text it sent. The built-in methods are:

| method | reads |
|---|---|
| `core.url_prefix` | the first segment of the path, `/fr/about` |
| `core.browser` | `Accept-Language` |
| `core.query` | `?language=fr` |
| `core.cookie` | the cookie `__Host-lang` (`lang` when the scheme is `http`) |
| `core.account` | the signed-in person's preference |
| `core.subdomain` | the host, `fr.example.com` |

A module adds methods in its manifest (modules.md), and the host program adds
its own, named `host.<name>`, with `gdefcore_host_add_language_method()` before
it serves. They are the same struct as the built-in ones and are listed by the
same names; `gdefcore_language_methods()` gives all that may be listed. Such a
method is given the request through the call's accessors, which never hand it
the session cookie or the `Cookie`, `Authorization` or `Proxy-Authorization`
headers. What it answers is checked: the `Vary` names it reports are HTTP
tokens of at most 64 bytes, and a prefix it takes ends on a segment boundary
and leaves a page's path. A detection that fails or answers otherwise names
nothing, a `link()` that fails leaves the reference as it was, and either way
what was rendered is not cached.

By default a prefix wins and otherwise the browser's setting does. A method in
the URL (the prefix, the query) always runs, so that a prefix is taken off the
path even when a method above it wins. The choice reports what was consulted,
for `Vary`: every header or cookie a method read, whether or not it won, and
none on a site with one language.

`Accept-Language` is read by weight, earlier first among equals; a range with
`q=0` is refused, and so is a declared language whose most specific covering
range is refused. A malformed range is passed over, only the first 64 ranges
are read, and a header over 4096 bytes is ignored.

Some first path segments are never negotiated and have no prefixed form
(`gdefcore_language_excluded_at()`), so `/fr/admin` is not a page. A path that
is not site-relative (`gdefcore_language_path_relative()`), before or after its
prefix is taken off, is not one either.

A method in the URL also writes links. `gdefcore_language_link()` marks a
reference as the request's own URL was marked, or for another language: it
takes every method's mark off and lets the first enabled method that can
express the language write it. Templates reach it as `url()` and `url_in()`
(render.md). The render key holds what the links are written from, so a
fragment rendered for `/fr/about` is not served to a visitor whose browser
asked for French at `/about`.

`core.subdomain` reads `core.language_hosts`, `tag=host[:port]` pairs local to
an environment. Hosts are compared without regard to case, a trailing dot or a
port. The default language's host is a fallback: it names that language only
when no other method in the URL matched, so a prefix on it still works. A link
into the language being read stays relative; one into a language with a host of
its own is `https://host[:port]/path` (`http` when the scheme is `http`); a
language without a host is said on the default's host by the next method in the
URL. Once any host is set the default language has one, and every declared
language has a host or another enabled method in the URL: a save that would
break this is refused, while disabling a module never is, and leaves the links
it could have written as they were. A host application should save only hosts
it serves the site at.

The `core.language_switcher` widget offers a declared language only when
choosing it would show it to this visitor: it writes the destination (and for a
form the cookie and the preference the choice would save) and asks
`gdefcore_language_choose()` about it, so a method above the one that would
record the choice hides it. A destination on another language's host is asked
about without any cookie or signed-in person, since none reaches it. A form is
offered only for a page of at most `GDEFCORE_LANGUAGE_PATH_MAX` bytes. A signed-in person, and anyone where `core.cookie`
is enabled, is given forms that post `language` and `to` to `/language`;
otherwise links. A signed-in person's forms carry their token and are never
cached. With nothing to offer it draws nothing. A host lets it draw with
`gdefcore_language_switcher_bind()` and adds what
`gdefcore_language_switcher_vary()` reports to the response's `Vary`.

A **resolved** read answers in the first language of a chain that has the
value. The chain is the declared languages among the tag asked for and its
truncations (`fr-CA`, then `fr`), then the record's source, where it stops.
The tag asked for is the call's, or with NULL the request's
(`gdefcore_request_set_language()`), which unset is the site's default.
A translatable value and each item of a shared list fall back one by one; a
per-language list falls back whole, to the first language that has a list,
empty or not. Taking a language out of `core.languages` skips it in chains and
keeps its translations. `gdefcore_access_read()`, `_tree()`,
`_revision_values()`, a list's filter, sort and condition, views and rendering
read resolved, and say which language each value came from. The render key
holds the request's chain; a read with another chain marks the request
uncacheable.

Everything else is **exact**, one language's own content with nothing filled
in: `gdefcore_entity_*` reads, forms, diffs, drafts, history, staging and
export. A resolved tree cannot be saved, or every value it borrowed would
become a translation. Grants and the columns a relation reads are decided on
the source, so a decision is the same in every language.

A download is the one read that looks past the chain: a file is given to a
principal who may read a reference field naming it in **any** stored language,
declared or not, and the upload sweep keeps a file for as long as one does
(upload.h). Those reads are exact, one language at a time, so no fallback can
hide a reference.

## The entity record

An entity is a record plus append-only revisions (SPEC decisions 9-11, as
access SPEC decision 13 leaves them):

| Fact | Where | Meaning |
| --- | --- | --- |
| published | the port's state | whether the public may see the entity |
| deleted | the port's state | a soft delete: a cleared entity reads as one with no content |
| revision | the port's record | the newest revision, which is always the content: there is no active-revision pointer, so no older revision is the content without a new revision that copies it |
| creator | the port's record | whoever made the entity, set once and never again; none for the system |
| version | core's counter `core.v:<id>` | moved by every write that touches the entity, a draft, a publish, an unpublish and a clear included, none of which need move the revision. `can()`'s memo, the render read set and a form's base are keyed on it. |
| draft | the port's draft | only of a published entity: at most one working copy, never a revision, recording the revision it was made from |

`gdefcore_entity_values` takes the view: `GDEFCORE_VIEW_PUBLISHED` is the
newest revision while the entity is published (a miss otherwise),
`GDEFCORE_VIEW_CURRENT` is the newest revision whether or not it is, and
`GDEFCORE_VIEW_DRAFT` is the draft over it, where there is one. A draft is in
no list, no query and no reader's view, and no condition reads it.

`gdefcore_entity_values_many` reads several fields of one entity in one read
of it, each as `gdefcore_entity_values` would give it. A caller that needs five
fields of an entity should not read the entity five times: each read loads the
entity's type, its languages and its trees from the store, and a page of work
that read five fields of each of twenty entities ran a hundred sets of
statements instead of twenty. A field with no value is a count of 0 and not an
error; an entity that cannot be read in the view is
`GDEFCORE_ERR_INVALID`, as for the single read.

An entity's creator and a revision's author are different things. A revision's
author is whoever wrote that revision, so an editor who saves someone else's
post is the author of their revision and of nothing else. The entity's
creator is who made it, and `own` means it. `gdefcore_entity_actor` returns
the newest revision's author and `gdefcore_entity_creator` the entity's
creator. A draft records who wrote it last (the record `core.draft`, keyed by
public id), and a publish applies it as that author's revision, so publishing
does not make the publisher the author (defect 1.5.3).

| Operation | Revision | Draft | Published | Version |
| --- | --- | --- | --- | --- |
| `gdefcore_entity_create` | none: the id is reserved by an empty draft, and there is no port entity | the reservation | no | 0 |
| `gdefcore_entity_save_draft`, published | none | written; it builds on the draft there is, made from the newest revision | unchanged | +1 |
| `gdefcore_entity_save_draft`, not published | the next, as a save writes it; nothing when the values are those the entity has. The first save of a reserved id makes the port entity, with the actor as its creator; a cleared entity comes back | none | no | +1 when anything was written |
| `gdefcore_entity_save` ("save and publish") | the next, from the draft when it was made from the newest revision, else from the newest; nothing when the values are those the entity has, which `gdefcore_changeset_revision` says | consumed | yes | +1 when anything was written |
| `gdefcore_entity_publish` | the draft applied as the next, only on the revision it was made from (a moved head is a conflict and writes nothing), with the draft's author as its author, validated against the type as it is now and refused for a new value of an erased subject (subjects.md); with no draft, none | applied | yes | +1 when anything was written |
| `gdefcore_entity_unpublish` | none without a draft; with one, see below | gone | no | +1 when anything was written |
| `gdefcore_changeset_revert_to(seq)` | a copy of `seq` as the next (none when the content is already that); a cleared entity is no longer deleted | unchanged | unchanged | +1 |
| `gdefcore_changeset_revert` (legacy) | as `revert_to(newest - 1)`; a clear when the newest is the first | | | |
| `gdefcore_entity_clear` (a revert of the first revision) | none: every revision stays | dropped | no, and deleted | +1 |

### Saving without publishing, and required fields

Drafts hold unfinished edits to published content. Content that is not
published has no second copy to protect, so saving it without publishing
writes its next revision, unpublished, and its history holds every save.

A required field is what a **published** entity cannot be without. A save
that publishes asks for it when it is staged; a save without publishing does
not. A publish asks for it when it is applied, against the type as it is then,
whether or not there is a draft, and the refusal names the field. The storage
port holds the same rule over every write, so a revert that would leave a
published entity without one is refused too. A field with no values is
cleared; an empty text is a value.

### Unpublishing an entity with a draft

A draft is never silently destroyed. A content entity's draft made from the
newest revision, that fits its type, becomes the next revision and the current
values. A stale draft, one of a configuration or built-in type, or one a
presave or validate hook refuses, is written to the history as a revision, and
the current values are put back on top of it. A draft that cannot be written,
because it does not fit its type as the type is now or names an erased
subject, is deleted, and `gdefcore_changeset_draft_dropped()` names the
entity. Revisions are the draft author's. An unpublish that writes one fires
the write-path hooks as a save does; no hook refuses it.

### Publishing a draft

A draft is applied only on the revision it was made from (CAP-S4): a publish
of a draft whose entity has a newer revision (a revert, or another writer
between the draft and its publish) is a conflict and writes nothing. A draft
is validated against its type as the type is when it is applied (AD-14): a
value of a field the type no longer has (unless it is what the entity holds
there now), a value not of its field's type, or a required field missing
refuses the publish in words (`gdefcore_changeset_refusal`), and the draft
stays. A save
consumes the draft: it saves the working copy when the draft was made from
the newest revision, and otherwise saves on the newest revision and drops
the stale draft. A revert, like a save, refuses a revision that holds a
personal value that is not sealed (a revision written before the field was
personal). There is no hard delete: erasure is by key (AD-19), not by
deleting records, and a cleared entity is brought back by a revert to one of
its revisions or by a save.

### Scheduled publish

`gdefcore_entity_schedule_publish(catalog, actor, id, T)` publishes an
entity at time `T` (AD-14: "scheduled publish applies a draft at a time";
story S6c). It is a job row in the tenant's store (AD-33), a port record
`core.sched/<20-digit T>.<public id>` holding who scheduled it, beside the
entity's one schedule, `core.sched.id/<public id>` (`pending`, `done`,
`conflict` or `refused`, and `T`), which a new schedule replaces and
`gdefcore_entity_unschedule` cancels. A runner calls `gdefcore_schedule_run`
(or `gdefcore_schedule_due` and `gdefcore_schedule_apply` one job at a time)
with the time it is: each due job is a changeset that publishes the entity as
its scheduler, and that changeset's write reads the job row again and deletes
it, so a job is applied once, whichever runner reaches it first, and never
before `T`. The publish is an ordinary one: the draft the entity has then is
validated against its type as it is then and applied on the revision it was
made from, as its author's revision; a moved head ends the job as a conflict
and a refused draft ends it as refused, each keeping the draft and leaving no
revision. With no draft the job only sets the published flag. Clearing the
entity cancels its schedule, so a cleared entity is not brought back. The
time is milliseconds since 1970 UTC; a civil time and zone are the caller's
to convert. The path that schedules asks the permission to publish, and a job
asks it again when it runs, of its scheduler, as of that moment and the entity
as then stored: a person who has lost the right since, by a role taken away or
a condition that no longer holds, does not publish through the job they left
behind. The job ends as `refused`, the draft is kept and no revision is
written. A job that names no scheduler is asked as the anonymous principal, so
it publishes only where anonymous may. A question that cannot be answered never
grants: a failure a later run can mend (the allocator, the store) leaves the
job pending, and any other refuses it.

`gdefcore_type_define` writes a type without moving the config epoch, so a
content save can still be the epoch's first step. A changeset that defines
or changes a type is high risk. Apply of a high-risk changeset requires the
touched machine names, sorted, one per line. Apply is one port write: the
revisions, the drafts, the states, the type records, the version counters and
the epoch, which moves in that write. A port error aborts the write, and
nothing of the changeset is kept.

Serializing a changeset yields `defiant-changeset/1`: an ordered list of
relative paths and UTF-8 bytes. The `revert` and `unpublish` words, the `ver`
and `target` files and a field's type words are additions to `/1`: a reader
from before them refuses the unknown word or file as corrupt. (The `activate`
word went with `activate`, story S6b.) An `unpublish` carries no values and no
draft: it acts on the draft the entity has where the patch is applied
("Unpublishing an entity with a draft" above);
`publish` carries them for the diff but apply publishes the draft as the store
has it, not what the patch says it is. A patch made against a
version the entity has since left is a conflict, whatever the epoch says.

| Path | Bytes |
| --- | --- |
| `format` | `defiant-changeset/1` |
| `epoch` | the decimal epoch the changeset was prepared against |
| `actor` | optional canonical public id |
| `entity/<id>/type` | the entity's machine name |
| `entity/<id>/base` | the decimal sequence the save was prepared against |
| `entity/<id>/ver` | the decimal version of the entity the change was staged against (optional; absent means the version at parse time) |
| `entity/<id>/op` | `save`, `draft`, `publish`, `revert`, `unpublish` or `clear` |
| `entity/<id>/target` | the decimal sequence a `revert` copies |
| `entity/<id>/lang/<lang>/<field>/<index>` | one field value |
| `entity/<id>/item/<lang>/<field>/<index>` | the decimal item id of that value, for a translatable or per-language list |
| `entity/<id>/empty/<lang>/<field>` | no bytes: that list is empty |
| `entity/<id>/clear/<lang>/<field>` | no bytes: the language had that field and no longer has it |
| `entity/<id>/source` | the source language of a new record that has more than one |
| `entity/<id>/subject/<lang>/<field>/<index>` | the canonical public id of the subject of that value, for a personal field (story S6c; an addition to `/1`) |
| `type/<machine>/kind` | `content` or `config`, then ` subjects` for a type whose entities are subjects (story S7) |
| `type/<machine>/field/<name>` | `required one`, `required many`, `optional one`, or `optional many`, then ` personal` for a personal field that takes the entity's own subject or ` personal:<reference>` for one that names a reference (story S7), then the type word when it is not text (`integer`, `decimal <scale>`, `float`, `boolean`, `date`, `datetime`, `reference`), then, for a reference that names targets, ` to:<type>,<type>`, then ` indexed` for the index hint, ` translatable`, ` per-language`, then the constraints after a `|` |

A field may be called `kind`: `type/core.template/field/kind` is that field,
and not the kind of a type called `core.template/field`. The parser takes
`type/<machine>/kind` as a type's kind only when the machine name has no slash.

Parsing that list is untrusted. `..`, an absolute path, a byte that is not
UTF-8, and a public id that fails its check are refused. A failing check is
not looked up, and nothing is written.

## Querying a type's entities

`gdefcore_entity_query_current()` is the unfiltered list with a predicate: it
runs the port's query over entities (defiant-storage `query.h`, "Over
entities") on the type's current tables, with the entities that are something
now (saved, and not cleared) and the predicate the caller hands it, and
returns the public ids in the query's order, with the total. The predicate is
of the port's form: typed field operands, the entity's facts (published,
deleted, creator, the newest revision and its author) and EXISTS over
another type. The query takes a fallback order of languages; with none it reads
each record's source.
The fields a declaration indexes are indexed by the store, so an equality, an
`in`, a range or a sort on one reads its answer and not the table.

This function filters nothing for a principal; it is not a way to read for
one. `gdefcore_access_list()` builds a principal's access filter into the
predicate it hands it (access.md, "Lists").

## Groups, multiples and order

Since story S6d a field may be a **group** (`GDEFCORE_Field::type` is
`GDEFSTOR_FIELD_GROUP`): it holds items, each with the fields in
`GDEFCORE_Field::children`, recursively, at most `GDEFSTOR_MODEL_MAX_DEPTH`
groups deep. Any field may be **multiple** (`GDEFCORE_Field::many`), a group
included; a group that is not multiple holds at most one item. A group is a
field of the entity, never an entity of its own (AD-14): a change anywhere in
it is a change to the entity, one revision of its one history. A group holds
no value, so it is never personal or indexed, has no constraint and no scale,
and `required` on it means at least one item. A field is named by its path,
the names from the root group joined by `.`: `lines.taxes.rate`. Core's
declaration maps to the port's field tree one to one; the type record lists
every field by its path, in pre-order.

The purchase order is the design's own example and core's fixture
(`tests/test_groups.cpp`): lines with taxes and with discounts that have
breakdowns, and shipments with packages with tracking events.

**The flat calls see the root.** `gdefcore_entity_save()`, the field
enumeration (`gdefcore_type_field_count()` and its siblings), conditions,
forms and lists see the root group's fields that hold values, and nothing
else; for a type with no group that is every field, and nothing about such a
type has changed. A flat save of a type with groups keeps the group items as
they are. `gdefcore_type_tree_field_count()` and `gdefcore_type_tree_field()`
describe every field at every depth. A condition naming a group or a field
inside one is refused as one naming a field the type lacks: conditions on
nested fields are deferred (storage SPEC, "Deferred").

**Trees.** `GDEFCORE_Tree` is one language's content in texts: item 0 is the
root and holds the root's single fields; every other item sits under a group
field (and holds that group's single fields and items of its own) or under a
multiple single field (and holds one value, its own). Values are canonical
texts, as `gdefcore_entity_values()` gives them. `gdefcore_tree_save()` and
`gdefcore_tree_save_draft()` stage a tree as the language's whole content;
`gdefcore_entity_tree()` and `gdefcore_entity_revision_tree()` read one
unfiltered, and `gdefcore_access_tree()` reads one as a principal may.

**Constraints at every depth.** A tree save holds each value to the constraints
its field declares (a minimum and maximum length in bytes, a range for a whole
number, a pattern that must match the whole value), at any depth: the root's, a
group item's at any level, and an item of a multiple field inside a group. A
value that breaks one stages nothing and is `GDEFCORE_ERR_INVALID`;
`gdefcore_changeset_refusal()` then names the field by its path and says what it
broke (`lines.taxes.rate: outside the range the field allows`). A personal value
is sealed at that point, so its constraints are checked where it was open. The
form layer checks the root's constraints when a form is signed; the tree save is
where a nested value, which is on no form token, is held to them.

**Item ids are the port's and stable.** A tree read from storage carries each
item's id; a tree staged for a save names an item the entity has by its id and
a new one by 0, and states order by the order it adds items. So:

- only what changed is written: a tracking event appended three groups deep
  is one item version and one revision, and an item named by its id whose
  values and place are the same writes nothing;
- a reorder (the same items, by their ids, in another order) changes order
  keys and nothing else;
- a tree equal to the current one writes no revision.

The flat API keeps matching a multiple field's values by position (the k-th
value in the item that holds the k-th value now), as it always has; a tree
names them by id.

**Personal fields inside groups name their subject source**
(`GDEFCORE_Field::subject`): a sibling field that is a single, non-personal
reference, whose value in the same item is the subject of the value
(AD-19). A field of the root may name one too, or leave it NULL for the
entity's own subject, on a type whose entities are subjects (story S7). A
value is sealed for its field's path (`gdefcore_subject_seal(...,
"contacts.note", ...)`), and every place that opens one, the save's MAC and
its plaintext comparison, the read path, the export and the re-index, opens it
under that path.

**In a changeset patch** a definition writes one file per field, named by the
field's path (`type/site.order/field/lines.taxes.rate`), and a group is a field
line whose type is `group` (`optional many group`). The parser builds the tree
from the paths, in whatever order the files come; a field whose group has no
line of its own is `GDEFCORE_ERR_CORRUPT`, and a group with no field is
refused. The limits are the definition's own: the number of fields at every
depth, the depth, and the patch limits on a path's length.

**Not yet:** the patch form (`defiant-changeset/1`) has no file for a group's
items, so `gdefcore_changeset_serialize()` refuses a changeset that stages
group items (`GDEFCORE_ERR_UNSUPPORTED`), and forms for groups are the
site-admin stories'.
