# Views

A **view** is a stored list of records: which type, which rows, in what order
and what is shown of each, values reached by **paths** through references,
reverse references, lists and relations, with list settings, filters, offered
sorts, arguments and a permission. It is configuration data, a **view
definition** (`viewdef.h`), saved and changed as a changeset like a menu or a
template, so a change takes effect on a running site with no deploy. A
definition is checked, stored and run.

The header states the path syntax, the caps, what is closed to every
definition and what "no value" means. [Running one](#running-a-definition) is
`viewrun.h`.

The `recent` pane of the starter kit is something else, `core.view` (a type, a
limit, a template and one sort), drawn by the render layer.

## View definitions

### Building one

`gdefcore_viewdef_init()` gives an empty definition with a page size of 50 and
one required filter, `(= state "published")`, which a builder may keep, change
or remove. Fill in the name, the base type and at least one field, then:

- `gdefcore_viewdef_validate()` checks it, with a reason naming the path,
  filter or argument it refuses;
- `gdefcore_viewdef_explain()` writes everything it resolves to as text;
- `gdefcore_viewdef_may_run()` says whether a request's principal may run it.

Beside what does not resolve, an argument's value or a constant bound to a
filter's parameter that holds a carriage return is refused (a browser form
cannot send one back), and so is a list cap above `INT64_MAX`. A stage stores a
condition in its canonical form, which has none; a definition written past a
stage whose condition holds a carriage return is refused for the same reason.

A filter names an argument as a bare `$name` where a constant may stand. Each
argument has a source:

| Source | Value |
| --- | --- |
| `url` | a token the caller read from the path |
| `exposed` | a value the visitor chose |
| `principal` | the request's own principal: this is what "my own" means, and a caller cannot name it |
| `fixed` | a constant stored with the view |

A `url` or `exposed` argument may carry a default, used when the caller gives
none or an empty one. A value is compared as a value: it cannot become an
operator, a field or another clause, whatever it holds. No argument may be
called `language`, `sort` or `page`, which are query parameters of their own.

`gdefcore_view_operators()` gives the operators a field of each kind may use.
It is the table an editor offers, and a test checks it against what is
accepted.

| Kind | Operators |
| --- | --- |
| text | `=` `!=` `in` `contains` `starts-with` |
| reference, boolean | `=` `!=` `in` |
| integer, decimal, float, date, date and time | `=` `!=` `<` `<=` `>` `>=` `in` |

Its `format` says what a run gives: a page, a CSV file or a JSON file (below).

A module may declare named paths and filters for definitions to use; see
[modules](modules.md).

### Storing one

A stored definition is an entity of the configuration type `core.viewdef`.
A view's name is 1 to 64 of `a-z`, `0-9`, `-` and `_`.
`gdefcore_viewdef_stage()` stages one into a changeset under its name,
replacing a view of that name; `gdefcore_viewdef_get()`,
`gdefcore_viewdef_names()` and `gdefcore_viewdef_resolve()` read them back.
Reverse steps are saved in full and conditions canonically.
`gdefcore_viewdef_explain()` is how two definitions that resolve are compared;
`gdefcore_viewdef_same()` compares them member by member, and needs no schema,
for a stored view that no longer resolves.

`gdefcore_viewdef_rename()` stages a definition under a new name onto the view
of the old one: the same entity, so its id, history, grants and schedules stay.
It takes the permissions a save takes, checks off judged on that view, and is
refused when the new name is empty, when there is no view of the old name, when
another view has the new
one, or when the changeset already writes a view of either. With the names the
same it is a save. Layouts, menus and links that name the view are not
rewritten.

`gdefcore_viewdef_delete()` stages deleting one. It takes the permission a save
takes, decided before anything is said about the name, and the apply checks it
again. The entity is cleared, so its revisions stay and an undo brings the view
back. The name is free at once. Whatever placed the view is not refused for
this: it shows nothing, and a run by that name is not found.

The `view` [layout widget](layouts.md) runs the published definition of the
view it names, for the viewer, as a page with no pager, sort choice or form
whatever the definition's format, and without a fragment cache. Its template has
the layout's fuel. A view that is not there or not for this viewer, and one with
no row to show, draws nothing. One that a row budget or a limit refuses, or
whose template the fuel stops, draws nothing too, and the request carries the
note `defiant.view.refused`; one that fails carries `defiant.view.failed`. Each
value is the views' names, separated by commas, for the host to log. Any refusal
or failure leaves the request uncacheable.

A definition also says how its result is shown:

- `template_name`: the template the view is drawn with, by name; empty is
  `view-table`. It is at most 120 bytes with no control character.
- `actions`: up to eight actions, such as `update`, that a run answers for each
  row. Each is at most 64 bytes with no control character, and none is named
  twice.

Both are checked by their form only, are kept with the stored definition and
are part of the explain text. A run asks the definition's actions and the
caller's together and refuses more than eight of them.

#### The template it draws with

The template, `view-table` for a definition that names none, has to exist and
be of kind `core.viewresult`. It is looked for as the draw looks for it: by
name, among the published templates, with a body. The apply judges this on
what the changeset leaves, and refuses, naming the view:

- a save, a publish of a draft, an undo or a scheduled publish of a view that
  would be left without its template;
- a change to the templates that would leave a stored view without the one it
  draws with now: a delete, a rename, a change of kind, an undo, a publish of
  a draft or an unpublish. An unpublished view is stored still.

A draft beside a published template or view changes nothing until it is
published. Removing a view and its template in one changeset is allowed.
Unpublishing a view and a restore are not refused for this, and a view that
has no template already blocks nothing. A module's enable, disable or update
is never refused for a stored view: it writes no template or view, so it takes
none away, while a template or view written by the same changeset is judged
like any other. What is not checked is what a template reads from a module. A
disable that removes a function or variable a stored template uses is applied,
and that template then draws with the missing name as null
([templates](templates.md)) until it is edited or the module is enabled again.
`gdefcore_template_preview()` lists the views a changeset would leave without
their template, as `GDEFCORE_ISSUE_BREAKS`.

#### Drawing the result

A run's result is drawn by the definition's template as one nested value,
`view`, with the same shape on every row whatever the data holds, and every
string in it escaped. [Templates](templates.md#the-result-of-a-view) says what
the value holds, which functions the template has and what the stored
`view-table` and `view-list` draw, and [rendering](render.md#a-views-result)
how much work a draw is given.

A drawn view has a [render key](access.md#the-render-key) of its own: the
request's, and a hash of what the run read before its query (the config epoch,
the [rewrite mark](access.md#the-render-key) and the write count of every type
a node reads, and of the relation rows when a hop or a condition reads a
relation), of the resolved definition
and the name of its template, of the query's languages, and of what the run
was asked (argument values, sort, page, list cap, row budget, actions). What
is written while a run is under way therefore files its output under a key no
later request computes. Every write of an entity counts under its type, in the
write that makes it, and preparing a view records each type it reads as a
dependency of the request. A definition that reads who asks puts the principal
in the key, and one that reads `now` the request's time. A request with more
dependencies than it keeps, and a page its template's budget cut short, are
not cached.

Writing one takes the permission `core.view.edit`, decided before anything is
said about what was sent. The apply checks every view a changeset writes,
whether it was staged by that call, by a save of the entity, by publishing a
draft, by an undo or by an import:

- it must be a definition and resolve against the types and modules the
  changeset leaves;
- no two views may share a name, in what is current or what is served: a
  draft that renames a view does not free the name it is still served under;
- a type change that would stop a stored view resolving is refused, naming the
  view and the path. A view that does not resolve already blocks nothing, and
  a changeset that enables, disables or updates a module is not refused for a
  stored view. A type defined by `gdefcore_type_define()`, outside a
  changeset, checks no view. Unpublishing a view checks nothing, so one that
  no longer resolves can be taken down.


### Running a definition

`gdefcore_viewrun()` runs the stored view of a name and
`gdefcore_viewrun_def()` a definition built in code; one definition gives the
same output either way. A run by name serves the **published** revision, by the
name that revision has, so unpublishing a view takes it down.
`gdefcore_viewdef_get()` reads what is current, for an editor. A definition
built in code is trusted, `unchecked` included: never build one from what a
request sent.

A run takes the reader and the request's language from the request, and an
options struct: argument values, the sort, the page, a list cap, a row budget,
actions, the base path of the page's links, a fragment cache. It goes in this order: the view's permission, the
definition resolved and the query lowered, the budgets, **one data statement**,
the access callbacks over the rows, the host's budgets again, and the draw by
the definition's template. The output is an HTML fragment, with the base rows
it holds, the total, and its render key. The template's budget for its own work
is the options' `fuel`, else a default; copying the result into the template is
paid for beside it.

A refused run says which of four it was, and nothing is cut to fit:

| Refusal | Result | When |
| --- | --- | --- |
| not found | `ERR_INVALID`, no text | no such view, unpublished, permission, a field the reader may read on no row used to filter or sort, a sort the view does not offer, a view that no longer resolves, a template gone or of another kind |
| bad argument | `ERR_INVALID` | a value that does not read as its argument's type |
| over budget | `ERR_LIMIT` | more rows than a budget allows |
| too large | `ERR_LIMIT` | more than one query holds, a result past what a template can be given, more than 8 actions between the definition and the caller, or a page its template's budget stops |

Every not-found is the same answer, so it says nothing about what exists, and
the permission is decided before anything that can answer `ERR_LIMIT` or a bad
argument.

A value given under a name that is no argument of the view is ignored. A bad
argument's text names the argument, and never repeats the value. The run gives
no row; a page is still drawn with its controls, so that the value can be put
right, and is returned with the refusal, uncacheable and never kept. A file has
no body. The value is not treated as absent: that would leave an optional
filter off and show more than was asked for.

#### Pager, sort and argument controls

With `base_path` set, the page's template is given `view.nav`
([templates](templates.md#the-result-of-a-view)), from which the stored
templates draw a pager, a sort choice and a form for the `exposed` arguments.
The path is site-relative, with no query, no fragment and no language; the
addresses under it are written in the request's language. They carry what the
visitor gave and nothing else of the run, so they name no principal or fixed
value. The path is part of the render key, and with it which arguments were
given. Without a base path a page has no controls.

#### Files: CSV and JSON

A definition's `format` is a page (the default), `csv` or `json`. A run of a
`csv` or `json` view writes a file instead of drawing a template. With
`as_page` it is drawn as a page, paged and needing no grant: what an editor's
preview shows.

- **It needs an `export` grant on the base type**, with access checks on or
  off; without one the view is not found. The grant is asked for that type: one
  held on another type is none. With checks on, the base rows are those the
  reader may both read and export, decided in the one data statement. Records a
  row reaches are cells of it, under `read` alone. With checks off, any export
  grant on the type, one held under a condition included, exports every row the
  view lists: the builder answers for what is shown, and the grant only opens
  the export. The render kit grants the administrator `export` on its posts.
- **It holds every match.** The page size and the page asked for are ignored,
  and a list with no cap from the definition or the caller is not cut at 100.
  What does not fit the row budget is refused. A stated list cap cuts the list,
  with no mark in the file.
- **Personal values** are opened as for a page. A file has no render key and is
  never cached.
- **Values** are canonical texts (`gdefcore_value_text()`), empty and refused
  ones `""`, unless the column names a value template (below). A column is headed by its label, else its path. A path through
  lists is, in JSON, a flat array of strings in item order, and in CSV one cell
  with its items joined by `, `.
- **JSON** is an array of objects keyed by heading, with `<`, `>`, `&` and
  control bytes escaped. A `json` view two of whose columns have one heading is
  refused when saved and when run.
- **CSV** is RFC 4180 with a header row. An empty field that is alone on its
  line is written `""`, since a blank line reads as no row. No cell is a formula to a spreadsheet:
  a field, a heading included, that starts with `=`, `+`, `-`, `@`, tab, CR,
  LF, NUL, a byte order mark or a full-width `=`, `+`, `-` or `@` begins with an
  added `'`. A negative number is one. A spreadsheet whose separator is not `,`
  splits inside a quoted field that does not start its line, so after every
  `;`, tab, CR and LF within a field an `'` is added where what follows would
  be a formula, and such a field is quoted.

#### A column's value template

A field of a `csv` or `json` definition may name a stored template of kind
`core.viewvalue` in `value_template`, and set `value_each` to run it for each
item of a list column
([templates](templates.md#a-value-in-a-csv-or-json-file)). A `page` view takes
none, and `value_each` needs a template and a column that goes through a list.

A stored view's value templates must exist, published, with a body and of that
kind, under the rule of [the template it draws
with](#the-template-it-draws-with): judged on what an apply leaves, never
refusing an unpublish of the view, a module changeset or a restore. The view's
own template is still required, since `as_page` draws with it.

At a run every value template is found, checked and compiled before the first
cell is written, with or without rows, and is given only what the file's reader
may read. A run that fails gives no file: a template gone or of another kind is
not found; one that fails is `GDEFCORE_VIEWRUN_TEMPLATE_FAILED`, "The template
for column `<heading>` failed."; one past a budget or a size limit is
`GDEFCORE_VIEWRUN_TOO_LARGE`. The grants are decided first, as for any file,
and a templated run makes the same data statement as one without.

#### The row budget

The setting `core.view_row_budget` (a number of at least 1, **10000** unless
changed, in the `core.site` group) is the most rows one run returns, base rows
and list items counted together, before a callback hides any. The operator
changes it while the site runs. A fraction is dropped. A caller's row budget can
only lower it, and no list cap passes it. A host adds budgets of its own, asked
before the query and after the fetch, with `gdefcore_viewrun_add_budget()`; they
apply to every run of the catalogs bound to that host, with no change to any
definition.

#### Personal values

A run shows personal values (subjects.md) through the subjects bound to the
catalog (`gdefcore_catalog_bind_subjects()`). What the reader may not read was
taken out before: a run with access checks decrypts only cells the reader may
read, and a definition with checks off decrypts for every reader, since its
builder answers for what it shows. Each value is opened after the fetch, and
only when the page is drawn, under the path of the field in its record's type,
wherever the view reaches it from.

| Case | What the template is given |
| --- | --- |
| the reader may read it | the plaintext, as text; its subject is recorded on the request |
| its subject is erased | `[erased]` |
| the catalog has no subjects bound | an empty value, never the ciphertext; a filter on a personal value is not found |

A stored value that does not open under its subject's key fails the run with
`ERR_CORRUPT`. The rows a run held are overwritten when it frees them.

A page with personal values is kept like any other, with the subjects it
decrypted, and erasing one purges it: **bind the cache to the subjects**
(`gdefcore_subject_bind_cache()`). A page that decrypted more subjects than a
request records (`GDEFCORE_REQUEST_SUBJECTS_MAX`) is not kept. Whether the
catalog had subjects is part of the key, so a page drawn with them is not found
by a catalog without.

#### The fragment cache

The cache is the caller's and optional. A page is looked for under its render
key once the rows are fetched, and drawn and kept when it is not there. It is
kept under the key taken after the draw, which is where a draw finds that the
page depends on who asks. A page that is found records on the request the
subjects the kept fragment names (`gdefcore_fragment_get_recording()`), so that
what is composed around it is purged with them; and a subject erased while a
page was being drawn is purged right after the page is kept.

### The query a view becomes

A resolved definition is lowered, for one request, to the one nested query of
the storage port (`nested_query.h` in defiant-storage), so that a page of
records with their lists is one call of the backend however many records it
has. The reader's access rules go into it (below).

- Each step of a path is a node: the items of a list, the record a reference
  names, the records that refer to this one, the rows of a relation and the
  record at their other end, and the creator's account. A relation is read
  from its published rows, matched by its name and the hop's constants.
- A hop's condition narrows the records that step reaches. Under a list of
  references, an item whose record is not reached is not an item.
- A reference read as a value (shown, filtered on, sorted by, or an operand of
  a trim) is read as the record it names. A record that is deleted or was
  never saved gives its id to nothing, and a list of references drops it.
- A required filter whose argument has no value gives no rows; an optional one
  is left out. A list's trim works the same way on that list's items.
- The sort is the one named, else the first offered; an unknown name is
  refused. Records that tie are in creation order.
- Every list shown is capped, at the caller's cap where one is given, which
  replaces the definition's upward too, else at its own, else at 100. A row
  budget refuses a result of more rows than it.
- A condition on a personal value is compared by its blind value, and is
  refused where no subject keys are given.

### What a reader is shown

A run applies the reader's access rules, in the query itself except for what
an access callback decides:

- A record the reader may not read is not a row, not a list item and not a
  counted one. A record reached through a reference is left empty when the
  reader may not read it, or when it is not published.
- A field the reader may not read is empty where it is shown. A filter, a trim
  or a sort over it is refused as it would be for a field that does not exist,
  in the same words, whether the view names it or a module's filter or hop
  does.
- A field an access callback governs may be shown and not filtered, trimmed or
  sorted by. The callbacks are asked after the fetch, once for a page: a value
  they refuse is emptied (and marked locked where the field asks for that), a
  list they refuse is gone and its row stays.
- A record reached through a refused reference that had a value has no id, and
  every cell and list under it is marked locked where the field asks for that,
  whether or not the record's own fields hold anything.
- A result carries the public id and type of each row's record and of each
  record a single step of a shown path reaches, where there is one to show.
- A personal value comes back sealed, with the subject that opens it.
- A reference that is personal, or that declares no target type, is a stored id
  no record's rules can be put on: a shown one is empty. Turning the field's
  checks off shows it. Filtering and sorting on such a field follow the field's
  own rules, as for any value.
- The view's permission decides who may run it at all, before anything about
  the request is looked at.

The fallback that decides a list entity by entity
([access](access.md#compiled-and-the-fallback)) does not apply to views: a run
that one query cannot hold is refused with a limit, never evaluated.

### Checks off

A definition may turn the reader's rules off, which is how a public page shows
an author's name to people who may not read accounts:

- `unchecked` on the definition: no row and no field rules anywhere in it.
- A path rule (`GDEFCORE_ViewDef_PathRule`) with `unchecked` on a **record
  path** (a reference, a list of records, a reverse step, a relation, a named
  path or `@creator`): no rules for that step and everything below it.
- With `unchecked` on a **value path**: that field's rule only. The rules that
  choose its record still apply.

A rule covers the paths that start with its spelling, and must name a path the
view uses. The same record reached by another spelling, a named path over the
same field for one, stays checked. Where one record is read both ways for its
fields, the checked rule holds.

Checks off changes nothing else. A deleted record is absent, the view's
permission is asked, closed types and fields stay closed, filtering and
sorting on a governed field stay refused, personal values come back sealed and
actions are answered as for any view. Where checks are off for a field its
callbacks are not asked.

**Publication** stays. The base has the published rule among its filters, which
a builder may remove. Every other record a view reaches must be published, the
account of a creator included, unless a path rule on that record path says
`unpublished`.

Under that rule an unpublished record is shown to a reader whose `read` grants
cover it, as `gdefcore_access_sees_saved()` answers, and to nobody else: an
`own` grant covers the reader's own records, a condition has to hold on the
record, and a reader with no grant on the type sees none. Field rules and
callbacks apply as for a published record. The rule takes no
`core.view.unchecked`, as removing the base filter takes none. The record's
actions are still answered as `gdefcore_access_can()` answers, so its `read` is
refused while it is unpublished.

Writing a view with checks off (creating it, changing it, saving a draft,
publishing, reverting or scheduling a publish) takes the permission
`core.view.unchecked` beside `core.view.edit`, decided on that view. The
apply's confirmation has a line for each such view, naming what is unchecked
and which of those values are personal or governed by a callback:

```
core.viewdef
View `bylines`: access checks are off for `author`.
```

`gdefcore_changeset_confirmation()` gives that whole text, which is what an
editor shows before it applies: the apply of a high-risk change takes exactly
those bytes. It asks no permission, and refuses a changeset that was applied.
An editor that builds only a `GDEFCORE_ViewDef`, such as the web host's
`/admin/views`, can therefore write any view code can.

Unpublishing a view is never refused for its draft. A view is configuration, so
the draft goes into the history and what is current stays; reverting to it, or
publishing, is asked as any write is.

A restore brings every view back with checks on and reports the ones it
changed (`gdefcore_restore_held_view()`): somebody who holds
`core.view.unchecked` here turns them off again. A path rule that only turned
checks off is emptied; drafts are kept, whether or not they read as a
definition.

### What is refused

At the apply, naming the view and the path:

- a filter or a sort on a governed field, and a range or a sort on a personal
  one;
- a path or type change that gives a shown or filtered path two kinds of value,
  or that removes something a stored view's path uses (a module changeset is
  not refused for a stored view);
- a view that on its own needs more than one query holds (with every filter and
  trim applied, each offered sort, the longest language chain of the site and
  eight action tests on every record), and a type change that would make a
  stored view that fits one;
- a condition grant that on its own is too large to compile, naming the
  permission, whether it is declared or comes with a module that is enabled.
  Revoking, disabling, updating a module and changing the site's languages are
  never refused.

A run that only the reader's grants together make too large ends in a limit
that says so.

A module enable is never refused for a stored view, and it can stop one that
runs today:

- a field callback on a field the view filters, trims or sorts by, or on the
  field (or a group holding it) that a reverse step goes back over, or on
  `principal` of `core.account` where the view takes `@creator`: the run is
  refused, naming the field;
- the columns a callback adds to the query can take a view that fits one query
  past it: the run ends in a limit.

The enable's confirmation has a line for each stored view it would stop in
either way. A disable or an update of a module that removes a path or filter a
view uses is not refused either, and that view's run then says what is
missing.
