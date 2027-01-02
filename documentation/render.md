# Rendering

A page has one layout, which is a display: a page template plus an ordered
list of placements (`region widget [target]`) of widget types into the regions
that template declares. The page template declares its own region names. The
kernel does not. `main` and `side` belong to the base theme's two-column
template. Widget types, layouts and how one is chosen for a page are in
layouts.md.

Tang runs each template. The host registers that call with a segment
scope. When the scope runs out, the bytes already written are the page,
and that partial page is success. There is no socket and no
thread-local template.

## Safe by default

Every value the host binds into a template (a field, a title, a body, a
summary, and any later request, path or setting value) is bound with the
`HTML_ATTRIBUTE` tag. A template prints it bare, `<%= title %>`, and the
value is inert in element text and in both quote styles of an attribute
(`"` and `'` become entities; non-ASCII is left as written). Forgetting a
call cannot leak. A literal in a template is trusted as it always was.

The tag methods keep working. `.html` retags a value as plain HTML, which
does not escape quotes, so it is for element text only. `.raw` turns the
encoding off, and a template that uses it needs the `unsafe` marker on the
same line, or it does not validate (templates.md). `.percent` and `.javascript` encode for a query string and for a
script string.

The post body is escaped text, not markup: it is printed like any other
value. There is no sanitizer and no way to publish rich HTML through the
built-in templates.

The layout then pastes a pane's already-rendered HTML. That paste is
the one trusted insertion, and the comment on it is the marker. It is
trusted because the pane was produced by a template whose own values
were tagged. It is not escaped a second time.

### url()

Every template can call `url(x)` to build an `href` or `src`. It
returns `x` when the scheme is `http`, `https` or `mailto`, or when `x`
is a relative reference: it starts with `/`, `?`, `#`, `./` or `../`, or
is a path with no `:` before its first `/`. Anything else gives `#`, and
so does an argument that is not a string. The comparison ignores case,
leading ASCII whitespace and control characters, and tab, line feed and
carriage return anywhere, which is what a browser ignores, so
` JaVa\tScript:x` is refused. A network-path reference (`//host`, and
`/\host`, which a browser reads the same way) is not relative here and
gives `#`. The result keeps the `HTML_ATTRIBUTE` tag, so it is still
escaped inside the attribute.

```
<a href="<%= url(link) %>">read</a>
```

In a request whose language was chosen by a method that puts it in the URL
(entities.md, "Choosing a web request's language"), `url(x)` also writes that
language into `x`: `url("/about")` gives `/fr/about` on a page reached as
`/fr/...`. A reference that is not a path of this site, one under an excluded
segment such as `/admin`, and one that names a language already are not
changed. A request that was never negotiated, such as a preview, changes
nothing.

`url_in(x, tag)` is `url(x)` in the declared language `tag`, for a link to the
same page in another language:

```
<a href="<%= url_in("/about", "fr") %>">Français</a>
```

With no method that can put `tag` in the URL, it gives `x` unchanged.

Links written by hand in a template without `url()`, and links inside content
text, are not rewritten.

### Script strings

No built-in template produces inline `<script>` content. A value that
goes inside a script string must use the explicit `.javascript` form, and
the strict content security policy is the backstop. There is no linter for
this.

## Choosing a display

`/` has no entity and does not consult the route chain. Any other path is
resolved as a form path. The layout is then chosen by the route trie from the
site's selector rules and the modules' contributors (layouts.md); the starter kit
has a rule for the front page and one for pages whose entity is a `site.post`.
A path that does not resolve, and one no layout applies to, writes no bytes. A
request that may not read the entity gets that same error.

Render reads the newest revision of a published entity. A view lists through
the access filter, which reads the current tables only. An unpublished entity
has no reader's view, so it is absent; so is a draft, which readers never see.

## Summary

The recent-posts pane prints a summary of each post, newest first, at
most five.

1. A non-empty summary is used as written.
2. Otherwise, if the body contains `<!--break-->`, the summary is the
   text before the marker. The marker is not rendered.
3. Otherwise the body is trimmed to 600 Unicode code points on a
   whitespace boundary, without splitting a UTF-8 sequence.

## The kit

`gdefcore_render_kit` builds a tar archive with one member, named
`changeset`. It does not modify the catalog. `gdefcore_render_install`
reads that archive, applies the changeset, and stores
the recent-posts view, the two displays and the rules that choose them. When it
created the type `site.post` itself, it grants read of it to the anonymous
role, whose confirmation text is `anonymous means everyone without an account`,
and to the `admin` role: a signed-in principal holds none of the anonymous
role's grants. The `admin` role is also granted `export` on it, which a CSV or
JSON view needs (views.md). A `site.post` the site had already declared is the
site's own, and the kit grants nobody its reading or export.

A second install writes nothing once the front and post displays exist.
Until then, install defines those of the kit's five types (`core.display`,
`core.template`, `core.template-kind`, `core.view`, `site.post`) that the
catalog does not have, and leaves one it has as it is: an earlier install's, or
a type of the site's own under that name. It then writes whichever of the kinds,
the templates, the view, the displays and the grants are missing. Render never opens
the archive: after install, the store is the only source.

The changeset defines the types, among them `core.template-kind`. The
kinds (`core.page`, `core.pane` and the three navigation kinds of menus.md),
the templates, the types and permission of menus (`gdefcore_menu_declare()`) and of settings
(`gdefcore_settings_declare()`), the view and the displays are written after it applies, because an entity of a type
cannot be saved in the same changeset that defines the type. The kinds go
first and each template carries its kind, because a template is validated
against its kind as it is saved.

## Kinds and contracts

Every template has a kind, and render runs it against that kind's contract:
the Tang library a template is handed holds the contract's names and nothing
else. A value the host binds that the contract does not declare is not
there; a function the contract does not name is not there; the engine's
`math` and `random` are null. A template with no kind, or whose kind is not
stored, is refused with the error a missing template gets. Kinds, layering,
validation and the `unsafe` marker are in templates.md.

## The editor's preview

`gdefcore_render_sample()` runs a body that is not stored as a template of a
kind, against sample data, under an overlay that no shared cache may keep. See
"Previewing an edited body" in templates.md. A `core.template` also carries
two optional fields, `attached` (a public id) and `classification` (text),
which a module's grant of `core.template.edit` can be conditioned on
(templates.md, "Who may edit a template").

## A view's result

A view definition's result is drawn by a template of kind `core.viewresult`
([templates](templates.md#the-result-of-a-view)). The draw computes the
template's budget from the value it is given: 1,000,000, plus 64 for each node
of the value, plus 1 for each of its bytes. A page size has no maximum, so a
fixed budget would draw a large page empty.

Measured with the stored templates on posts that show an author, three tags and
two co-authors with their tags (10 rows of the value a post, about 115 nodes
and 2.9 KB), `view-table` needs 208,835 for 200 posts and 2,086,875 for 2,000,
and `view-list` 214,759 and 2,146,799: under ten a node. The computed budget
for 2,000 posts is about 21 million, which leaves a site's own template room to
do several times the work of the stored ones for each value.

The pager, sort choice and argument form of the stored templates cost the same
whatever the rows. With the most there can be, 8 sorts and 16 arguments of 256
bytes each on a middle page, they add about 8,500, and `view.nav` adds its own
nodes and bytes to the budget.

A template that runs out keeps what it wrote, as any render does; the draw says
it was cut short and marks the request so that no fragment of it is cached. A
value larger than a Tang value may be is refused with a limit and nothing is
drawn.

## A view's values in a CSV or JSON file

A column of a CSV or JSON view may name a stored template of kind
`core.viewvalue`, which writes the text of that column's cells
([templates](templates.md#a-value-in-a-csv-or-json-file)). The export and the
editor's preview of the kind run it the same way.

The template is called once for each output cell, a base row by a column, also
for an empty or locked one. With `value_each` it is called once for each item
of the column's list, and not at all for a list with none. It is given:

| Name | What it is |
|---|---|
| `cell` | `{value, lang, locked, values: [{value, lang, locked}], total, index, column: {key, label, type, list}}` |
| `row` | The row the value is in, as `view.rows[i]` of a page is |

`values` holds every item of the column's list, under `value_each` too, where
`value`, `lang` and `index` are the item's; for a list taken whole those three
are null. A column of one value has one entry. `locked` is true when the cell
is, when any list on the column's path is, and for a list taken whole when
every one of its values is. `total` counts the items of each fetched list
before its cap, so not those under an entry that an outer list's cap left out.
Each is made only when the template `use`s it. A contributed `text`, `markup`
or `number` variable is asked once for a file; the kind takes no `value`
variable. A failed allocation is `GDEFCORE_ERR_OOM`, never a failed template.

What the call prints is plain text, which the file's writer quotes. Nothing is
encoded for HTML; a segment tagged `percent` or `javascript` is encoded as the
engine encodes it. Leading and trailing ASCII white space of the template's own
text is dropped, and that of data is kept.

A template is found, checked against the kind's contract as it is now, and
compiled before the first cell is written, whether or not there are rows. A
file is whole or there is none: a template that is gone or no longer valid, an
error in the execution's list (a handled one included) or dropped from it, a
contribution that fails, or a budget or size limit stops the run, and no call
follows.

### The budgets

| Budget | Figure |
|---|---|
| Fuel of one call | 1,000,000, and 64 a node and 1 a byte of the largest row and cell of its column |
| Fuel of the run | 10,000,000, and for each call 20,000 and 64 a node and 1 a byte of its row and cell; never more than 1,000,000,000 |
| Memory of one column's context | 256 MiB |
| One result | 1 MiB |
| The templated text of one file | 64 MiB |

A template runs in the call's budget and the run's together. The columns are
run one after another, each with the fuel the ones before it left.

What was measured on a 32-thread x86-64 build host, for 10,000 rows of one to
four templated columns: the largest run (four columns that each join a list of
up to five items) used 4,300,000 fuel of its 40,000 calls and 3.3 MiB of
context memory, in 0.35 s; four columns that read `row` used 2,100,000 fuel and
took 0.64 s; upper-casing, cutting at 80 graphemes, and yes/no templates were
all under those. A loop that never ends is stopped by its call's budget after
about 7 ms; 238,000,000 fuel in one call took 1.8 s, so the ceiling bounds a
run at about 8 s of template work.

A run that passes a budget or a size limit is refused as
`GDEFCORE_VIEWRUN_TOO_LARGE`; any other failure of a template as
`GDEFCORE_VIEWRUN_TEMPLATE_FAILED`, naming the column and no row or value; a
template that is gone or of another kind is not found. A caller's
`GDEFCORE_ViewRun_Options::fuel` replaces the budget of one call.

## An entity in the context

`gdefcore_render_entity()` renders a stored template with one entity bound
to its kind's variable `entity` (story S6d), as the request's principal may
read it: the root's single fields are strings, each group and each multiple
field is a list in item order, a group's items are maps of the same shape at
every depth and a multiple field's items are its values. It is
`gdefcore_access_tree()` made into a value, so the access filter is applied
per field in every item: a field the reader may not read is absent from every
line that has it, as a field with no value is. A personal value of a field the
reader may read is its plaintext, decrypted by that read after the filter
allowed it, or `[erased]` (story S7); a catalog with no subjects bound
renders none.

```
<% use entity; %><% for (line : entity.lines) { %><%= line.sku %>
<% for (tax : line.taxes) { %><%= tax.name %><% } %><% } %>
```

## The fragment cache (story S7)

A render that decrypted a personal value records its subject on the request
(`gdefcore_request_record_subject()`). `GDEFCORE_FragmentCache` keeps rendered
fragments under a key (the render key, `gdefcore_access_render_key()`, which
holds no personal value) with the subjects the request recorded
(`gdefcore_fragment_put()`). A fragment is looked up with a key taken before
it is rendered and kept under one taken after: a render may find that it
depends on who asks, and a signed-in request that does, under a key that names
no principal, is not kept. Bound to the tenant's subjects
(`gdefcore_subject_bind_cache()`), erasure's third step purges every fragment
that depends on the erased subject, and keeps the rest; binding replays the
ledger into the cache. A request whose subject set overflowed
(`GDEFCORE_REQUEST_SUBJECTS_MAX`) is not cached. The cache is in this process,
locked for several threads, first in, first out at its capacity; a cluster's
other nodes purge their own (AD-26's bus, not built). A tree read opens every
personal value the reader may see, so a fragment of an entity depends on the
subjects of all of them, whether or not its template printed them.
