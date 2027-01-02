# Access

A tenant starts with three roles and one admin principal. The roles are
`admin`, `authenticated`, and `anonymous`. The principal holds `admin`.
It is not an account. `admin` starts with no permissions.

`authenticated` and `anonymous` are states. A request with no principal is
anonymous. A request with a principal is authenticated. Those two roles
cannot be assigned and cannot be deleted.

Admin is every permission granted to the `admin` role. The filter still
applies. There is no skip: no decision reads a role's name, so the role holds
what it was granted and a grant taken from it (`gdefcore_access_revoke()`) is
gone at the next decision. The last principal who holds `admin` cannot lose the
role and cannot be removed.

## The admin area

Every page of the admin area is gated by a permission, and the route's own check
is the only authorization there is (adminarea.h). The pages that already meant a
permission use it: templates, menus, layouts, settings. The others have one of
their own, declared by `gdefcore_admin_declare()`:

| Permission | Action | Governs |
|---|---|---|
| Use the admin area | `core.admin.use` | the admin home and the More screen |
| Write posts | `core.post.write` | writing a post, and undoing a change to one |
| Undo changes | `core.admin.undo` | the undo page |
| Undo changes to roles | `core.role.revert` | undoing a change to a role |
| See what is granted | `core.access.read` | the matrix below |

The front page editor asks `core.layout.edit`, which already governs the layouts
it edits. A page is never reachable with a grant that does not govern it: the
undo page lists and undoes only what the viewer holds the permission of the
thing for, and holding `core.admin.undo` alone shows nothing to undo.

`gdefcore_admin_seed()` is the first administrator's: it declares what the pages
ask and grants each permission to the `admin` role, **once** (it does nothing
when `core.admin.use` is already declared), so a program that starts again does
not give back a grant that someone revoked. The grants it makes are ordinary
role grants, in the matrix like any other.

## Permissions

A permission has a plain-language label, the module that declared it, an
action, and a condition. The condition is `any` entity of a type, or
`own`. `own` is true when the entity's **creator** is the request principal:
the principal of its first revision, recorded on the entity record then and
never changed. An editor who saves someone's post becomes the creator of their
revision and not of the post, so the author keeps `own` and the editor does not
gain it. An entity with no creator is not anyone's own. There is no separate
permission named "own".

A condition can also be an expression (conditions.md), declared with
`condition_text` instead of the integer. `any` and `own` are the expressions
`(= type "T")` and `(and (= type "T") (= creator principal))`, and a grant that
uses the integers keeps its exact meaning. Access is default deny and purely
additive: a condition only says which entities a grant covers, and a
condition that cannot be decided covers none.

A new permission is granted to nobody, `admin` included, until a
changeset grants it. Granting to `authenticated` or `anonymous` is high
risk. The confirmation for authenticated is the line

```
authenticated means everyone with an account
```

The confirmation for anonymous is the line

```
anonymous means everyone without an account
```

A wrong confirmation writes nothing. Any other grant confirms with
`core.role`. A permission change is a high-risk changeset and can be
reverted.

Milestone 1 ships one role template, `Editor`. Copying it creates a
tenant role with permission to update its own `core.node` entities. The
copy is not the template. `Moderator` and `Usher` are not templates. A
second copy is a different role.

## The filter

The filter is a table of grants, rebuilt from storage at the current
config epoch. `gdefcore_entity_values` stays the unfiltered preview.
`gdefcore_access_read` is the read a principal uses.

A public id the principal may not see is the same error as an id that
does not exist, and no field value is returned. A field the principal
may not read is absent, not an empty string. A list returns only the
visible public ids, and its count is that number. A filter or a sort
that names a field the principal may not read, or a field that does not
exist, is the same error, and no row is returned.

A grant whose condition is an expression is evaluated for each candidate
entity, as the system, by `gdefcore_condition_eval()` (a read, a permits
question, and the reference for a list). A list is compiled instead: see
"Lists" below. An entity whose only grant has a false condition answers the
principal exactly as an id that was never created does. If a condition cannot
be decided (an allocation fails, a store read fails, the stored text no longer
parses, a field is gone from the type or is personal) the grant does not hold,
the read answers as for a hidden entity, and the request carries the note
`defiant.condition.failed` with the value `1`.

A field inside a group (story S6d) is named by its path in a field-read
permission (`lines.price`). `gdefcore_access_tree()` reads an entity's tree
through the filter: the entity as `gdefcore_access_read()` sees it, with each
field's read grants applied in every item that has the field, so a field the
principal may not read is absent from the root and from every group item, and
a group the principal may not read is absent with all its items. A condition
still reads only the root's fields (nested conditions are deferred), so the
answer for a field is the same in every item of one entity.

## Lists

`gdefcore_access_list()` returns the public ids of the published entities (see
"Unpublished records" for the opt-in) of a
type for which some read grant of the principal holds (an acting principal's
ceiling too, AD-12), narrowed by the list's own filter, sorts and condition.
`gdefcore_access_list_page()` also returns the total, and
`gdefcore_access_count()` only the total: **the number of entities the
principal may see that match, whatever the page**. A principal who may see 3 of
10 has a total of 3. `GDEFCORE_Access_List` has a `size` member, which must be
`sizeof(GDEFCORE_Access_List)`; any other size is `GDEFCORE_ERR_INVALID`. Its
members are the filter, `offset`, `limit`, a second sort key, a descending flag
for each key, `condition` (a condition of condition.h, validated against the
type, ANDed with the access filter: it narrows and never widens) and `flags`.
A member the list does not use is zero or NULL: a single equality filter, a
single ascending sort, every row.

Order is the sort keys (the first value of the field as the call's language
shows it, none before any value, compared as bytes), and last the order the entities
were created in; so a page is always a slice of one total order. The old list
sorted with `qsort`, whose order for equal keys was not defined; it is now
stable. A key containing a NUL byte used to be compared up to the NUL; it is
now compared in full. `limit` 0 is every row; a larger `limit` than
`GDEFCORE_ACCESS_LIST_MAX_LIMIT` (200) is clamped to it.

### Unpublished records

Every list and read is of published records unless the caller asks otherwise.
A screen where records are worked on asks:

- `GDEFCORE_ACCESS_LIST_UNPUBLISHED` in `flags` lists, and counts, every saved
  record that is not deleted, published or not. The filter, both sort keys and
  the condition read the current values, compiled and entity by entity alike.
- `gdefcore_access_read_saved()` is `gdefcore_access_read()` of such a record,
  with its current values.
- `gdefcore_access_sees_saved()` answers `can(read)` for one without the
  published requirement.

Only the published requirement is dropped. The read grants, an acting
principal's ceiling, the field grants, the conditions and the locked indicator
are what they are elsewhere, so whoever may read a record of the type by them
sees it on such a screen before it is published. A deleted record, and an id
never saved, are in none of the three.

`gdefcore_access_can_new()` is the question for a record that is not stored
yet: may the principal do an action to the record it is creating? It is decided
with the principal as creator. A grant holds when it is unconditioned, when it
is `own`, or when its expression reads no field, state or `revision.creator`
and is true with `creator` read as the principal; a grant that needs stored
values, or an access callback, does not hold. A screen uses it to offer
`publish` beside "create"; once the record is stored, `gdefcore_access_can()`
decides on the record itself.

### The language of a grant

A grant's condition reads each record's **source** language, whatever language
a list, a count or a read is asked in. So whether a principal may see an entity
does not depend on the language of the request: a `de` list, an `en` list and a
direct decision agree. What the list itself asks is read as the list's
language shows the record, falling back value by value
([entities.md](entities.md), "Reading across languages"): its filter, its sort
keys and its own `condition`. One storage query does both, since it marks the
grant's operands to read the source.

### Compiled, and the fallback

A list is compiled into a storage query (`gdefstor` query form, see
defiant-storage's `documentation/query.md`) and the store finds, orders, counts
and pages the rows. The predicate is: the entity record's published flag is
set, **and** one of the read grants of the type holds, **and** the filter and
the condition hold. Each grant is its base (`any` is true, `own` is "the
record's creator is the principal", an expression is `plan.h` compiling it)
and, for an agent, one of the acting principal's grants for the same permission
with its base. Since story S6b this is the port's query over the type's
current tables (defiant-storage `query.h`), with the list's
fallback order of languages: a field is a typed operand of the entity's newest
revision;
`creator`, the published fact and `revision.creator` (the newest revision's
author) are the entity record's; a relation is an EXISTS over its rows; `now`
and `principal` are constants of the request. A draft, and an older revision,
are never read: the current tables hold neither. `gdefcore_condition_eval()` remains the reference:
the compiled predicate selects the entities it holds on, including where it
cannot decide (an operand that fails ends the evaluation and the condition does
not hold, `not` included; `plan.h` carries that as a second predicate, "the
evaluation reaches a failure").

A view ([views](views.md#what-a-reader-is-shown)) compiles the same rules
into its one query and has no fallback: what follows is about lists.

The list is decided entity by entity instead, with the same rows in the same
order and the same total, when:

- a filter, a sort or the condition names a field that has a field-level
  read grant declared on it (whether the principal may name it is decided per
  entity, and a refusal refuses the whole list);
- a filter or a sort names a personal field (its stored value is ciphertext,
  which the query form never reads: a *condition* naming one is refused);
- the compiled predicate is over a cap of the query form (8192 nodes, 64
  deep), or a plan builds more than 6000 nodes; or
- `GDEFCORE_ACCESS_LIST_EVALUATE` is set, which is how a test or a person
  can ask for the reference.

A condition that tests a relation (`related`, conditions.md) is compiled as a
semi-join over the relation's rows, with the entity as the outer row, in both
backends; the list notes each relation it used on the request at the relation's
version, so the render key's `reads:` digest moves with its rows. A relation
that is no longer declared is a failure, and the grant is out of the list.

After a successful list the request carries the note `defiant.access.list`,
`planned` or `evaluated`. A grant whose condition cannot be read (the stored
text no longer parses) does not hold, and the request carries
`defiant.condition.failed`; a compiled list sets that note when a condition
*could* fail to decide (it names a personal field or one the type lacks), where
the evaluated list sets it when an entity reaches the failure.

A module may declare permissions. Enabling it does not grant them. The
confirmation is the module name, then those permission labels, sorted,
one per line. Apply with that text enables the module and grants those
permissions to `admin`. Any other confirmation is refused. A module that also
declares grants adds one line for each, in words, between those lines in sort
order: `Module <name> grants <label> (<risk> risk): <the condition in English>`.
A confirmation without that line is refused, so nothing is granted that was not
shown.

## A grant under a condition

`gdefcore_access_grant_when()` grants a declared permission to a role under a
condition of the grant's own. The role holds the permission where the new
condition holds as well as the one the permission was declared with, so a grant
can narrow a permission and never widen it: a permission declared `own` and
granted `(= field.group "a")` is held for the person's own posts of group a,
not for all their own and not for all of group a. The text is validated against
the permission's type, and refused with nothing written if it is not valid, if
the confirmation is wrong, or if the role or the permission is unknown. The
confirmations are those of `gdefcore_access_grant()`.

The grant is stored as a permission of its own, declared by the same module
with the same action, type and field, whose label is the label and a suffix
that names the combined condition (`#when:` and sixteen hex digits of its
hash). The same condition granted twice is one grant; a different condition is
another. `gdefcore_access_role_grants()` names it as stored; the matrix shows
the label as declared. If the combined condition is past a limit of
conditions.md (4096 bytes, 256 nodes, depth 16) the grant is refused with
`GDEFCORE_ERR_LIMIT`.

## Grants of modules

A module can declare grants in its manifest (modules.md): a permission it
declared itself, or one the kernel declared, a condition, and nothing else.
While the module is enabled, a principal holds the permission for every entity
the condition holds on, whether or not any role grants it, and the anonymous
state does too unless the condition reads the principal. Roles and modules add:
any grant that holds allows, and the order they are met in never matters.
Disabling the module removes its grants from every decision with the same
changeset, because they are read from the module host's enabled set and are
never copied into a role.

A module grant stands on its own condition. It is not narrowed by the integer
condition (`any` or `own`) its permission was declared with, because the module
declared both and the matrix shows what the grant does. A grant is inert, not
widened, when its permission is not declared (yet), is declared by a module
other than the grant's own or the kernel, or differs from the grant in type or
field.

## How many grants

A role holds at most `GDEFCORE_ACCESS_ROLE_GRANTS_MAX` (16384) grants. A site
whose administrator holds six permissions for each content type has room for
more than two thousand types. The bound is on the role's stored list, and it
replaces the catalog's `max_values` for that field alone. Granting past it is
`GDEFCORE_ERR_LIMIT` and writes nothing. A role that holds more all the same
grants nothing: what needs it is refused, never answered from part of the list.
A save, a tree save and a patch all hold it, also when `max_values` is set
higher. Enabling a module adds its permissions to the admin role, so an enable
that the role has no room for is `GDEFCORE_ERR_LIMIT` before anything is
written. The catalog does not keep a model of more than 65536 roles,
permissions and role grants between requests.
A principal has at most eight assigned roles beside its state. Permissions,
field permissions, module grants and the grants of an acting principal have no
bound of their own.

A decision copies only the grants that can bear on it (those of the type asked
about, or of the action for `gdefcore_access_permits()`), so a site with
hundreds of types is decided over the same handful of grants as a small one,
after one pass over the principal's list. The roles' lists are parsed once for
each config epoch (see the model below). A view's access rules and the render
key take every grant the principal holds. Writing a grant rewrites the role's
whole list, and a revision keeps it.

A query has its own bounds. A list whose access predicate is past the query
form's is decided entity by entity, with the same rows. A view is refused
(`GDEFCORE_ERR_LIMIT`, views.md). Neither ever drops a condition to make a
query fit.

A changeset's patch form is held to `GDEFCORE_Limits.max_patch_files` (128 by
default), one file for each value. Parsing a patch that writes a long grant
list needs a larger limit.

## Access callbacks

Some answers cannot be data: "has this reader paid for this article". A
module registers an **access callback** (modules.md) that grants a permission
it may grant, decided per entity by the module's code, for one of two scopes
(access SPEC, "Three scopes"):

- **field**: may this principal read (or write) this field of this entity, on
  a row the principal can already see. Its permission names the field.
- **operation**: may this principal do this to this one entity (edit, delete,
  publish, show a tab). Its permission is entity-wide and is not a row action
  (`gdefcore_access_row_action()`: `read`, or an action with a part `list`,
  `search`, `count` or `export`).

Row scope, whether an entity is in a list or counted, is refused when the
module is installed, and an operation callback on a row action when it is
enabled: a list compiles its filter into the storage query, and a per-row
callback would break paging and counts and open an oracle. A list never asks
a callback anything (`gdefcore_access_list()`).

A callback is one more grant: it grants or has no opinion and never denies
(AD-10 as amended). It is asked only when no other grant of the permission
holds, and:

- **batched**: a list keeps the page it returned as the request's next batch
  (`gdefcore_request_set_batch()`), and the first question about one of those
  entities asks about all of them, up to `GDEFCORE_CALLBACK_BATCH_MAX`, in one
  call;
- **memoized per request**: by callback, principal, acting principal, entity
  and the entity's version, so a second read in the request, of the field or a
  tree, asks nothing, and a changed entity is a new question. A batch's
  versions are read in one call and held until a write of the same process
  moves a version or a list gives the request a new batch, so a page of
  governed values costs no read for each row; a write by another process is
  seen by the next list or request;
- **bounded**: a call has the fuel and the timeout its registration declares
  (never past the request's deadline) and costs the request
  `GDEFCORE_CALLBACK_REQUEST_FUEL`; a callback runs in process (remote
  callbacks are deferred, D1), so the timeout is measured: a call that
  returns after it counts for nothing;
- **fail closed**: an error returned, a malformed answer, fuel spent past the
  call's, a timeout, no request fuel left, and a callback asked from inside a
  callback each grant nothing, for every entity of the call, for the rest of
  the request. The request's note `defiant.callback.failed` says
  `<module>.<name> <reason>` (`trapped`, `malformed`, `out-of-fuel`,
  `timed-out`, `request-fuel`, `reentered`), and the request is uncacheable. It
  is not an error of the read or `can()` that asked: another grant still
  grants.

At type level (`gdefcore_access_can()` with no entity,
`gdefcore_access_permits()`, a create's field check) there is no entity to
ask, so a callback grant holds nothing there.

### Governed fields

A field a field callback of an enabled module governs
(`gdefcore_access_field_governed()`) is unusable in a filter, a sort or a
condition by anyone, administrators and those who may read it included: a
list naming it in its filter or either sort is refused, and a condition
naming it, a list's or a grant's, is refused at validation ("the field is
decided by an access callback and cannot be tested") and does not hold when
evaluated or compiled, so the field cannot be probed through a list. Core has
no search or aggregate; whatever adds one asks the same question. Disabling
the module ends it.

### The locked indicator

A field callback may opt its field in to the locked indicator
(`GDEFCORE_CALLBACK_LOCKED`; access SPEC decision 4, a deliberate exception
to AD-11's "absent, not hidden"). Then, to a principal the field is refused to
and only when it has a value, `gdefcore_access_read()` answers a count of 0
and `out_locked` 1, and `gdefcore_access_tree()` leaves the value out and
marks the field locked on its item (`gdefcore_tree_locked()`). The value is
never returned. Without the flag a refused field is absent, as any other.
Templates bind the filtered tree as before, so a locked field is absent from
a render until the template contract can carry it (deferred D2).

### A grant that names a governed field is suspended

A grant's condition may name a field (`field.body`). When an enabled module's
field callback decides that field, the condition cannot be tested (above), so
the grant holds nothing: it is **suspended**. Enabling the module therefore
can take away what a role's grant, or another module's grant, gave. Three
rules keep that from happening quietly:

- **The enable lists it.** `gdefcore_module_enable()` finds every grant that
  names a field the module decides (every role's grants, and the grants of
  the modules the changeset leaves enabled, the module's own included) and
  adds a line each to the typed confirmation
  (`gdefcore_access_stage_module_suspensions()`): `Module billing suspends
  role clerk's grant View articles (<condition in words>): its condition
  names field body of news.article, which that module decides per entity with
  its callback paid, so the grant holds nothing until no enabled module
  decides that field.` An enable confirmed without those lines enables
  nothing.
- **The matrix shows it.** Its row is marked
  (`GDEFCORE_Access_Matrix_Row::suspended`), names every enabled module that
  decides such a field (`suspended_by`, sorted, `billing, ledger`) and says
  in its words that it is suspended by them. Only a grant whose condition
  names a governed field is marked; the others of the same role are not.
- **It resumes by itself.** Suspension is derived from the set of enabled
  modules each time a condition is read; nothing is stored. Disabling one of
  two modules that decide a field leaves the grant suspended by the other;
  disabling the last resumes it. The evaluator's refusal of a governed field
  stays behind it as the backstop: a suspended grant that were evaluated would
  fail closed, and be reported as a failure, which a state the enable
  confirmed must not be.

A restore holds such a grant too. `gdefcore_access_hold_for_confirmation()`
takes, from a role that is not a state, the grants that a governed field
suspends (the role keeps the rest) and tells its callback, with
`GDEFCORE_Access_Held::suspended_by`, so that
`gdefcore_subject_restore()` reports it in words and applies it only when
someone grants it again (`core.role`). That is judged by the modules enabled
in the store being restored, so the restore binds the catalog to the host.

### Several sources, and which one allowed it

Grants combine by union (access SPEC, "The model"): a role's grants, an
enabled module's grants and the callbacks of enabled modules, in that order.
Any one that allows allows; one with no opinion adds nothing; one that fails,
traps or times out grants nothing and cancels no other source's allow. The
order is also what is asked: a callback is called only when no grant before it
holds. A condition that cannot be decided beside a grant that holds does not
make the decision an error (`gdefcore_access_can()` is a yes, and the request
carries `defiant.condition.failed`); with nothing else to allow it, it is an
undecided question, as it always was.

`gdefcore_access_decide()` is the same decision, and names the source that
allowed it: `GDEFCORE_ACCESS_SOURCE_ROLE` (and the role), `_MODULE` (and the
module) or `_CALLBACK` (the module and the callback's name), with the
permission's label. It builds no view; it is what an explain view will read.

## Acting for a person

A request can name an acting principal (an agent or a delegate) besides its
principal. The decision is the intersection of the two sets (AD-12): a grant of
the principal's allows only where one of the acting principal's **role** grants
for the same permission (action, type and field) also holds on the same entity,
with the person as the principal. Module grants are not part of the acting
principal's set: they are held by everyone who meets a condition, so counting
them for the agent would let a module grant lift an agent past what its own
roles allow. A module grant is therefore within the ceiling only where the
agent's roles also hold the permission. An acting principal that is the
principal changes nothing. If the acting principal's grants cannot be read,
nothing is allowed, and the request carries `defiant.condition.failed`. Read,
list, permits and the render key follow this; the render key names the acting
principal when it is not the principal.

## The actions

A permission names any action a module likes. These are the ones the kernel and
its entity paths ask about, with a constant each (`access.h`) so a path and the
grant it needs are spelled once:

| Constant | Action | What it lets a path do |
| --- | --- | --- |
| `GDEFCORE_ACTION_CREATE` | `create` | Add an entity. Asked of **the container the path names**, or at type level; see below. |
| `GDEFCORE_ACTION_READ` | `read` | See an entity as readers do. Needs the published flag. |
| `GDEFCORE_ACTION_UPDATE` | `update` | Save a draft. Decided on the entity as stored, before the change. |
| `GDEFCORE_ACTION_PUBLISH` | `publish` | Apply the entity's draft, if it has one, and set the published flag; and `unpublish`, which is the same permission. |
| `GDEFCORE_ACTION_DELETE` | `delete` | Clear the entity: unpublished and deleted, every revision kept. |
| `GDEFCORE_ACTION_REVISIONS_READ` | `revisions.read` | View history, field by field. |
| `GDEFCORE_ACTION_REVISIONS_REVERT` | `revisions.revert` | Write a new revision that copies an earlier one. |

There is no `revisions.activate`: access SPEC decision 13 retired the
active-revision pointer, so the newest revision is always the content and an
older one becomes it again only by a revert (story S6b).

The revision actions are asked of the entity's **current state**: the permission
`revisions.read` is decided on the entity as stored (its newest revision and its
creator), not on the revision being looked at, and it does not need the
published flag, because a revision view shows drafts that readers do not see.
A grant of any of them is rated at least an edit.

## The matrix

`gdefcore_access_matrix()` lists every effective grant: each role's grants
(including `authenticated` and `anonymous`) and the grants of the enabled
modules. A row has its source (`role <name>` or `module <name>`), the
permission's label, action, type and field, the condition in canonical form,
the condition in plain English, and a risk. Rows are sorted bytewise by source,
label, type, field and condition, so the order depends on nothing but the
grants. Only a principal granted `core.access.read` may read it (an acting
principal, if there is one, must hold it too); no role's name is asked, and
anyone else gets `GDEFCORE_ERR_INVALID`, as for a page that is not there, and no
row. A matrix
that cannot be read whole (a stored condition that no longer parses) is an
error, not a short matrix. The texts are plain: a page escapes them.

Disabling a module leaves, as it always did, the grant of its declared
permissions to `admin` that enabling made. That is a role grant, so the matrix
keeps showing it.

### The risk of a grant

`gdefcore_access_grant_risk_on()` is a pure function of the action, the field
the permission covers (if any), the condition, and whether the grant reaches the
anonymous state (the role `anonymous`, or a module grant whose condition does
not read the principal). The action is read in its dot-separated parts: an
action with a strong word (`delete`, `remove`, `erase`, `publish`, `unpublish`,
`admin`, `grant`, `revert`, `restore`, `activate`, `install`, `enable`,
`disable`) is strong; else one with an edit word (`update`, `edit`, `create`,
`save`, `draft`, `write`) is an edit; else one with a read word (`read`,
`view`, `list`, `search`, `count`, `export`) is a read; an action with none of
them is strong, so a name nobody recognises never lowers a rating. A part
`revisions` makes the action **at least an edit**, whatever its verb says:
`revisions.read` has the word `read`, but it shows revisions that nobody has
published, so it is not rated as the read it looks like. `revisions.revert` is
strong already. (`activate` stays a strong word for a module's own actions.)

- **High** when the condition bounds nothing (it names no type and reads
  nothing of the entity: `true`, a condition about the time or the principal
  alone, or `not` of a type); or the grant reaches the anonymous state and is
  not a read; or the action is strong and the condition reads neither the
  entity nor the principal; or the condition cannot be read.
- **Low** when the condition reads both the entity and the principal (`own`),
  or the grant is a read and the condition reads the entity or the principal.
- **Medium** otherwise: a grant of one field, an edit that nothing narrows, a
  read that nothing narrows.

Then one more rule, which looks at what the holder could do with the grant
(D15): a grant whose condition **tests a field that the same grant lets the
holder change** is rated one step higher (low to medium, medium to high). Take
`update` where `(= field.group "a")`: its holder can set `group` on a post they
may edit, and move it into the group that lets them edit it, or move one of
theirs out of reach of anyone else's grant; the grant can widen itself. The
actions that can change what a condition reads are `update`, `edit`, `save`,
`draft`, `write`, `revert`, `restore` and `activate` (so also
`revisions.revert`). A grant of a single field is
asked about that field only; an entity-wide grant is asked about every field
its condition names. A `create` is not one of them: its condition is evaluated
on the container the path names, and the holder does not change that. `own`
tests the creator, which no one can change, so it is never raised.
`gdefcore_access_grant_risk()` is the same function without the field and so
without this rule; the matrix and the enable confirmation use the `_on` form,
and the matrix says it in words after the condition: "the holder can change
the field that decides who may edit, so this is rated one step higher".

The story that defined this said "no type constraint" for the first high case.
A grant is always for one type, and a condition that reads the entity's data
bounds it, so a condition that names no type but reads a field is not high on
that ground.

## Grants that came in without the admin edit

A grant to `anonymous` or `authenticated` is what the admin edit asks a typed
confirmation for (`GDEFCORE_ACCESS_CONFIRM_ANONYMOUS`,
`GDEFCORE_ACCESS_CONFIRM_AUTHENTICATED`). Data that arrives without that edit,
a restored snapshot (AD-37), passes the same rule:
`gdefcore_access_hold_for_confirmation()` takes back, as the system, every grant
any role entity named for a state holds (every such entity, since an imported
one is untrusted), rates each as the matrix does, and says what each was and
which confirmation applies it again. The role gets one new revision that
grants nothing, so its history keeps what the snapshot said. A held grant is
applied with `gdefcore_access_grant()`, its stored label and the typed
confirmation, as any other grant to a state is. Grants to every other role are
restored as they were: the admin edit asks nothing of those beyond the role
change itself, except a grant whose condition names a field an enabled module
decides (below, "A grant that names a governed field is suspended"), which is
held and reported too. A restore calls it after its import, before it returns
(subjects.md, "Backups").

## What a decision reads, and what is kept

Every decision rests on the same few things the store holds as entities: the
roles with their grants, the permissions with what each declares (their action,
type, field and condition), and the roles of the principal, and of the acting
principal when there is one. Reading them takes about a hundred statements of the
store, and a page that lists twenty entities makes a decision for each, so
without more care that is most of what the page costs.

They change in one way: a changeset is applied, and applying one moves the
tenant's config epoch (`gdefcore_epoch()`) in the same write. So they are read
once for an epoch, as a *model*, and every decision made while the epoch is the
same uses that copy:

- **A request keeps the model it used** (under the request attachment
  `defiant.access.model`) and uses it again while the epoch it reads at the
  start of each decision is the one the model was read at. A write the request
  makes itself, or anyone else's, moves the epoch, and the request's next
  decision reads the store again. A request that is used with two catalogs
  keeps the model of whichever asked last, and a model is only ever used for
  the catalog that made it, even when both are at the same epoch.
- **The catalog keeps the newest model it has read**, for its requests to share:
  a request that has none of its own takes the catalog's when that is for the
  epoch it has just read, and reads the store only when it is not. So the
  requests of a catalog read the roles, the permissions and the roles of each
  principal once between them, and not once each, for as long as nothing is
  changed. It replaces what it kept only with a model of a later epoch, so a
  decision that read the store a moment before a write and finishes after it
  cannot put an older model in place of a newer. What is kept is freed with the
  catalog, and a model a request still holds is freed with the request.
- **The epoch is read before the model**, never after. A write that lands
  between the two leaves the model newer than the epoch it is filed under, so
  the next decision sees a later epoch and reads again; read in the other
  order, the model would be older than its epoch and would pass for current.
- **Epoch 0 is not kept.** A tenant no changeset has been applied to has
  nothing to keep, and an epoch that has not moved cannot say that nothing has
  changed.
- **What a module grants is never in the model.** The grants and access
  callbacks of enabled modules come from the module host, which the decision
  asks each time, so a module that is disabled stops granting at the next
  decision. Only the permission each grant names (its action, type and field)
  is looked up in the model.
- **A principal's roles are kept in the model that was read when it first
  asked**, at most 64 principals to a model, the oldest replaced. They are keyed
  by the principal's id, and the grants a principal holds are made from them for
  each decision; the roles kept for one principal are never used for another,
  an acting principal included. A model that is read at the same epoch for the
  next principal is the same model, so a principal is read from the store once
  for an epoch however many requests it makes.
- **Seeding is not asked of the store on every call.** A tenant starts with its
  roles and its admin principal, written by the first call that finds none; the
  later calls ask the model whether the admin role is there, and ask the store
  only when it is not.
- **What it costs.** Reading the model for a catalog that has read nothing is
  about 135 statements, however many entities the tenant holds. A page that lists
  entities, or a count, then runs about 20 statements, three of which read the
  epoch (one for each thing that needs the model); before the model was kept it
  ran 534, for a page of ten, a hundred or a thousand entities alike.

Everything the model holds is a copy of what the store says, made by the same
functions that read it from the store for the admin pages, so what is kept
cannot mean something other than what is read. The admin pages and every write
(a grant, a revoke, a role made or deleted, a principal given a role) still read
the store itself and not the model: a write that decides from a copy could
decide from one that another writer has already outdated.

A model is shared by the requests that hold it, so it has locks of its own, for
the count of requests holding it and for the principals it keeps, and the
catalog has one for the model it keeps. They protect the model and nothing else:
they do not make a catalog's store safe to read from several threads at once,
which it is not, so a catalog is used from one thread at a time as it is
everywhere else in the library.

## One can()

`gdefcore_access_can(catalog, request, permission, type, entity_id, &allowed)`
is the single answer to "may this principal do this to that". The route check
(`gdefcore_access_route_check()`), the tab list (`gdefcore_routes_tabs_visible()`),
the signed-form path (`gdefcore_form_authorize()`) and the template editor
(`gdefcore_template_authorize()`) all ask it, so a button, the page behind it
and the write it guards cannot disagree. It is the
one evaluator: roles, then the grants of enabled modules, with conditions
decided as for read, list and permits, and bounded by an acting principal's
ceiling.

- **With an entity**: allowed when a grant for the permission, on that type and
  not on a field, holds on that entity. A permission nobody declared, an entity
  that does not exist (or whose id is not one), an entity of another type, and
  an entity on which no grant holds are one answer: not allowed, with
  `GDEFCORE_OK`. It does not also require the principal to be able to *read*
  the entity: a site that lets someone edit what they may not read has told
  them, by the edit, that it is there; grant the read as well to avoid that. (It
  was chosen over requiring the read because the template editor has always
  worked on a grant to edit alone.) The permission `read` is the exception that
  follows from what a read is: it is of what readers see, so an entity that is
  not published (never published, unpublished, or cleared) is not readable and
  answers as one that is not there, as `gdefcore_access_read()` and
  `gdefcore_access_list()` do. All three ask the one helper, `reader_sees`, so
  they cannot disagree about it; the oracle sweep found the first version
  telling an anonymous visitor that a draft existed, and the list went on
  listing such entities until it asked too. A condition reads the entity's
  **newest revision** and its creator whether or not it is published (see
  conditions.md), so a grant on `update` over group a holds for an unpublished
  group a entity, and `own` matches its creator: its author can edit it while
  readers cannot see it.
- **As a write would leave it**: `gdefcore_access_can_with()` is the same
  decision about an entity, with some of its fields read as the text given
  (conditions.md). It is for a write whose destination is part of the question
  (a template moved to another kind), it is not remembered, and a caller asks
  the stored question as well so that no value can widen the answer.
- **With no entity** (type level): whether the principal could hold it for some
  entity of the type, the question `gdefcore_access_permits()` asks. It is not
  safe for deciding an operation on a specific entity and says nothing about
  one; a page, a tab or a button passes the entity.
- **Memo.** The answer is remembered on the request, keyed by principal, acting
  principal, permission, type, entity and the entity's version (the config
  epoch at type level). The version is `gdefcore_entity_version()`, which every
  write that touches the entity bumps, a draft, a publish, an unpublish and a
  clear included; the latest revision number moves for none of those, and a
  memo keyed on it answered a question about an entity that had become another
  one, so a question asked twice is answered once, an entity
  written within the request is a new question, and no principal's answer is
  served to another. The memo holds `GDEFCORE_REQUEST_MEMO_MAX` (256) answers
  and then starts over. Failures are not remembered.
- **Render key.** A call marks the request principal-dependent and records
  the (entity, version) it read in the request's read set
  (`gdefcore_request_record_dependency()`). `gdefcore_access_render_key()` adds a
  `reads:` line, a digest of the set, when there is one, so a fragment that
  depended on an entity is a different fragment once the entity changes; a set
  of more than 256 says `+overflow`. Because the key then carries the
  principal, no two principals share a fragment that asked. (There was no read
  set before: the key carried only the config epoch, which every applied
  changeset moves; this is the precise form of it.)
- **Fuel.** A request may be given a budget (`gdefcore_request_set_fuel()`; none
  means unlimited). A call costs `GDEFCORE_ACCESS_CAN_FUEL_HIT` (1) when the memo
  answers it and `GDEFCORE_ACCESS_CAN_FUEL_MISS` (4) when it is decided. Without
  enough, it is refused with `GDEFCORE_ERR_LIMIT` and `allowed` 0, and the
  budget is left empty.
- **Failure.** A store read, an allocation, a condition that could not be decided
  (any grant, even one that would not have been the one to allow) and a lack of
  fuel give `allowed` 0 and a result other than `GDEFCORE_OK`, which is the
  caller's to log. They never allow and are not remembered. Bad arguments are
  `GDEFCORE_ERR_INVALID`.

## Protection is on the path

SPEC decision 7: **a library function runs at the trust of its caller.**
`gdefcore_entity_save()`, `_save_draft()`, `_publish()`, `_unpublish()`,
`_clear()`, `gdefcore_changeset_revert()`, `_revert_to()`, `gdefcore_form_submit()` and
`gdefcore_form_publish()` check no permission, there is no second, guarded copy
of any of them, and `gdefcore_changeset_enforce_access()` and the flag behind it
are gone. A system job, an importer and a handler call them with the authority
they have. What stands in front of them is the **path**: a route that names the
permission it needs and the capture of the entity it is about, dispatched
through `gdefcore_access_route_check()`; the menu drawn by
`gdefcore_routes_tabs_visible()`; a button. The handler behind the route calls
the entity operation, and is reached only when the decision was a yes. The
equivalence gate (`Can.TheDecisionIsTheOperation`) compares `can()` with whether
the *path* is served and the entity changes, for every action in the vocabulary,
over twenty kinds of principal (an agent's ceiling and a module's grant among
them), with both outcomes counted.

Four exceptions remain, and are not this rule's to fix: `gdefcore_changeset_apply()`
still asks an authorize call, for a changeset that has a request, about what the
changeset writes: `gdefcore_template_authorize()` (templates.md),
`gdefcore_menu_authorize()` (menus.md), `gdefcore_layout_authorize()` (layouts.md)
and `gdefcore_settings_authorize()` (settings.md). Each is a permission check
inside a library function, and each asks the one decision: `gdefcore_access_can()`
about the entity as stored and `gdefcore_access_can_with()` about it as the write
leaves it, because a move or a new entity has a destination that no stored
entity can answer for. A changeset with no request is the operator's and is not
asked. A refusal writes nothing.

**A condition is evaluated only on the stored entity the path names, never on
submitted data (SPEC decision 8).** The evaluator has no parameter for values and
reads the newest revision with no changeset (`gdefcore_entity_values()` with a
NULL changeset), so a body cannot enter it; what the paths must get right is
*which* entity is asked about and *when*:

- **The target comes from the token.** A signed form binds its target and its
  base version with the session and the principal. `gdefcore_form_authorize()`
  asks `can()` about the token's target; the id the request itself names (a route
  capture, a hidden field) is only checked against it, and a request whose id is
  not the token's target is refused, not decided on either one.
  `gdefcore_form_submit_authorized()` is the path for an update: that question,
  then `gdefcore_form_submit()`.
- **Before the change, on what is stored.** The question is asked first, before
  anything is staged, of the entity's newest revision: `update` over
  `(= field.group "a")` holds for a post that is in group a now, whatever the
  body says the group will be; a post can be moved out of the group by someone who
  may edit it, and cannot be moved in by someone who may not.
- **Never the draft.** A draft beside the newest revision is not what is
  asked about (a post that is group a as published and group b as drafted is still
  group a).
- **The actor is the system's.** The creator of a revision is the principal of the
  request that wrote it, set by `gdefcore_changeset_prepare()`; `own` is the
  entity's creator, recorded at its first revision. No field of a form can name
  either, and a field called `author` is only a field.

**Create has no stored entity,** so no condition is evaluated on what is about to
be written. `gdefcore_access_can_create(catalog, request, container, ..., type,
fields...)` is checked against **the container the path names**: a route such as
`/group/:id/new` captures the container's id and its handler passes that capture
(never a value from the form), and the question is `create` of the container's
type, on the container as stored. With no container it is a type-level grant of
`create` on the type. Then, field by field, `gdefcore_access_can_field()`: a
field that no `create` permission limits is free, and one that a permission
declared for that field limits needs a grant that holds, with no stored entity to
look at. (Group is only an example; the kernel has no group type and no group
permission. The tests use a container type of their own.) An `update` permission
declared for one field is not enforced field by field by the signed-form path;
`gdefcore_access_can_field()` answers the question for a path that wants it.

## Revision views

`gdefcore_access_revision_values()` is the read behind a revision view. It asks
`revisions.read` of the entity as stored, then the field-read grants of the field,
as a live read applies them, and returns one field of one recorded revision. It
does not need the published flag. Not permitted, an entity that is not there
and a sequence that is no revision of the entity are one answer
(`GDEFCORE_ERR_INVALID`). A field the principal may not read, a field with no
value in that revision and a field the type lacks are
`GDEFCORE_REVISION_ABSENT` with no text, and cannot be told apart (story A7:
a hidden field answers as a missing one, in every output). A **personal** field is never shown as the ciphertext it is
stored as. Allowed, its value of that revision is decrypted then, with the
catalog's subjects (story S7): `GDEFCORE_REVISION_SHOWN` and the plaintext, or
`GDEFCORE_REVISION_ERASED` and `[erased]` for an erased subject. With no subjects
bound the answer is `GDEFCORE_REVISION_PERSONAL` and no text, and
`gdefcore_subject_revision_marker()` turns that into `GDEFCORE_REVISION_ERASED`
and the text `[erased]` when the subject ledger names the person the value belongs
to (the caller names them, as for `gdefcore_subject_read()`).
`gdefcore_entity_revision_values()` is the unfiltered preview that it is built
on, and shows the stored text.

The same holds on every read surface (story S7, subjects.md): a personal value
is decrypted only after the field filter allowed its field, by
`gdefcore_access_read()`, `gdefcore_access_tree()` (and so every render) and the
editor's form, `gdefcore_form_tree_for()`; a field the principal may not read is
absent and is not decrypted; each subject decrypted is recorded on the request
(`gdefcore_request_record_subject()`).

## The render key

Derived artifacts are keyed by the render key: tenant, config epoch,
edition, the hash of the granted permissions, overlay or `live`, and the
principal's public id when a compiled condition read the principal, or
`gdefcore_access_can()` was asked, and a digest of the entities and revisions
it read. The
hash covers labels, conditions (an expression by the hash of its canonical
text), types, fields and actions. A condition that reads the principal
(`principal`, `creator`, `revision.creator`) makes the key depend on who asks. It does not
cover role names. This edition is empty. The live overlay is `live`.

The config epoch and the [write counts](views.md#drawing-the-result) tell a key
that something changed, and some changes move neither. A restore brings every
counter back to what the data set held, the config epoch with them, so later
writes reuse values that have already meant other content. An
[erasure](subjects.md#erasure), a replay of its ledger and a re-index change
blind-index rows that filters read, with no entity write. Each of them writes a
fresh random rewrite mark into the store, in the write that changes it (a
restore's in the import's own write), and the key of a store that holds one
carries it on a `rewrite:` line.

A fragment for any other overlay is not stored in a shared cache. A
module's compiled filter is also keyed by the hash of that module's
bytes, not its name. Two principals with the same grants and an `own`
condition get different keys. Two with the same grants and only `any`
conditions get the same key.

A grant whose condition reads the time (`now`) makes the key depend on the
request's time (story A7): the key then carries a `time:` line with it, to the
second, so a fragment kept while the grant held is not found once it expired.
(Nothing else moves the key when a clock does; a configuration change moves
the epoch, a grant revoked changes the permissions' hash, a published flag
cleared or a changed entity moves what the request read, and a callback's
answer moves its validity token.)

A request that consulted an access callback depends on its principal, and
carries what the callback said of the cache (story A6): a validity token, or
the window of a time to live (the request's time divided by the TTL), one
line per callback in `gdefcore_request_validity_at()`, and the key a
`callbacks:` digest of them, so a changed token is a changed key. A callback
that declares no cacheability, or one that failed, makes the request
uncacheable (`gdefcore_request_cacheable()`): its key ends in `cache:none` and
`gdefcore_fragment_put()` refuses it.

## Holding a permission

`gdefcore_access_permits()` answers whether the request's principal holds a
permission, named by its action. Granting does not change: the declared
permission is granted to a role by its label, and a principal holds what the
roles it has, `authenticated` and `anonymous` hold. A name nobody declared and
a permission nobody was granted are both "not held", admin included. The
permission to edit templates, `core.template.edit`, is declared this way and
narrowed to a kind or a classification by the condition of the grant
(templates.md).

For a grant whose condition is an integer, held means a role was granted a
permission with that action, as it always did: the permission is not about one
entity. For an expression it means the condition could apply to something:
it holds for a hypothetical entity of the grant's type (which has no state,
no creator and no values) or for some entity of that type that exists. So an
`any` expression is held on a type with no entities yet, and an own
expression is held when the principal has authored one.

## The conditional access sweep

A value derived from a gated one is gated the same way (access SPEC, "Derived
values inherit gating", AD-25). `tests/test_sweep.cpp` takes a **canary**, a
value only an authorized reader may see (a post's body, or the whole post),
behind each way core has of gating one: a role's field grant, a callback, a
module's grant, a role's conditional grant, the published flag and the time.
Three principals stand beside it: A meets the condition and will lose it, B
meets it another way and keeps it, U never meets it. For every output the
library derives from the canary, U's answer holds no trace of it and A's and
B's does (the control: a sweep that cannot see the canary returns clean for
the wrong reason); then the condition changes, and A's answer holds none of it
either, while B's still does.

The outputs, and what exists: a read, a tree (and every render that binds it),
a revision view, a list (a filter on the field, the compiled and the
evaluated list), a count, the editor's form, the recent-posts summary built
from a body, an entity rendered through a template, and a fragment kept under
a render key. An export of a person and a snapshot take no principal (`RA` in
`tests/gate_surface.h`); the paths that hand them to one are routes that name a
permission, and the sweep reaches them through such routes: a person's export
only by the person it is about, a snapshot only by an operator, a snapshot
holding a personal value only sealed. The rows the store keeps (the current
tables and the blind index) hold no personal value as it was written, and an
erased person leaves none. **Core has no search, aggregate, feed or export of
entities.** `SweepList.EveryDerivedOutputIsListed` fails, naming the function,
when a public header declares one the sweep does not list, or a read made for a
principal (`RF`) that it does not list.

A field the principal may not read answers exactly as a field the type does
not have, in every output (`Oracle.AHiddenFieldAndAMissingFieldAnswerAlike`).
`tools/check-sweep.sh` plants a defect that makes each output carry the canary
and requires the named test to fail.
