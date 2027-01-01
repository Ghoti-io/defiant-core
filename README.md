# Ghoti.io Defiant Core

The heart of Defiant, a framework for websites and applications you run on your
own server. Core holds the rules: who has an account, who may do what, what
content looks like, how it changes over time, and how a page is put together from
templates. It never opens a socket, so any front end can sit on top of it.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

> **Early development.** Do not use Defiant for anything real yet. Its API and
> the way it stores data can still change.

**Contents:** [A first look](#a-first-look) · [How it fits together](#how-the-defiant-libraries-fit-together) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [More examples](#more-examples) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Defiant Core](#working-on-defiant-core)

## A first look

This program, `article.c`, defines a kind of content, saves an article, and then
corrects a typo in it. Both versions are kept.

```c
#include <ghoti.io/defiant-core/defiant-core.h>
#include <ghoti.io/defiant-storage-memory/defiant-storage-memory.h>
#include <stdio.h>
#include <string.h>

#define TEXT(s) (s), strlen(s)

// Change the title in one step: stage it, then apply it.
static int set_title(GDEFCORE_Catalog * site, const char * id,
    const char * title) {
  size_t length = strlen(title);
  GDEFCORE_Value value = {.size = sizeof value, .field = "title",
      .field_len = 5, .texts = &title, .text_lens = &length, .count = 1};
  GDEFCORE_Changeset * change = NULL;
  if (gdefcore_changeset_prepare(site, NULL, 0, &change) != GDEFCORE_OK) {
    return 0;
  }
  int ok = gdefcore_entity_save(change, TEXT(id), TEXT("en"), &value, 1)
          == GDEFCORE_OK
      && gdefcore_changeset_apply(change, NULL, 0) == GDEFCORE_OK;
  gdefcore_changeset_destroy(change);
  return ok;
}

static void show_title(GDEFCORE_Catalog * site, const char * id,
    uint64_t revision) {
  char ** texts = NULL;
  size_t * lengths = NULL;
  size_t count = 0;
  if (gdefcore_entity_revision_values(site, TEXT(id), revision, TEXT("en"),
          TEXT("title"), &texts, &lengths, &count) == GDEFCORE_OK) {
    printf("%d: %.*s\n", (int)revision, (int)lengths[0], texts[0]);
    gdefcore_values_free(site, texts, lengths, count);
  }
}

int main(void) {
  GDEFSTOR_Store * store = NULL;
  GDEFCORE_Catalog * site = NULL;
  if (gdefsmemory_store_create(NULL, NULL, &store) != GDEFSMEMORY_OK) {
    return 1;
  }

  // A catalog is one site's content. Every article has a title.
  GDEFCORE_Field title = {.size = sizeof title, .name = "title", .name_len = 5,
      .required = 1};
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  int ok = gdefcore_catalog_open(store, (const uint8_t *)"site-a", 6, NULL,
               NULL, &site) == GDEFCORE_OK
      && gdefcore_type_define(site, TEXT("site.article"), GDEFCORE_TYPE_CONTENT,
             &title, 1) == GDEFCORE_OK
      && gdefcore_entity_create(site, TEXT("site.article"), id, NULL)
          == GDEFCORE_OK
      && set_title(site, id, "Helo") && set_title(site, id, "Hello");
  if (ok) {
    show_title(site, id, 1);
    show_title(site, id, 2);
  }

  gdefcore_catalog_destroy(site);  // The catalog first, then its store.
  gdefstor_store_destroy(store);
  return ok ? 0 : 1;
}
```

It prints:

```
1: Helo
2: Hello
```

## How the Defiant libraries fit together

Defiant is a self-hosted framework: software for building websites and
applications that you run on your own server. It looks after accounts,
permissions, content with its full history, page templates and add-on modules.
One installation can hold several separate sites, and keeps their data apart. The
web is its first front end.

It is split into libraries, each building on the ones below it:

| If you want to... | Start with |
| --- | --- |
| Run a Defiant site, or see what it does | [Defiant Web](https://github.com/Ghoti-io/defiant-web) |
| Work with accounts, permissions, content and templates from C | [Defiant Core](https://github.com/Ghoti-io/defiant-core) |
| Store content with its history, without the rest of the framework | [Defiant Storage](https://github.com/Ghoti-io/defiant-storage), plus one of the next three |
| ...in memory, for tests | [Defiant Storage Memory](https://github.com/Ghoti-io/defiant-storage-memory) |
| ...in SQLite files | [Defiant Storage SQLite](https://github.com/Ghoti-io/defiant-storage-sqlite) |
| ...in PostgreSQL | [Defiant Storage Postgres](https://github.com/Ghoti-io/defiant-storage-postgres) |
| Add support for another SQL database | [Defiant Storage SQL](https://github.com/Ghoti-io/defiant-storage-sql) |
| Check that a page does not reveal internal ids | [Defiant Test](https://github.com/Ghoti-io/defiant-test) |

[Vendor SQLite](https://github.com/Ghoti-io/vendor-sqlite) is SQLite itself, packaged to build with the
rest. If you are new here, start with Defiant Web.

## Get it

Defiant Core comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o article article.c $(pkg-config --cflags --libs ghoti.io-defiant-core-0 ghoti.io-defiant-storage-memory-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

The headers live under `<ghoti.io/defiant-core/...>`, and
[`defiant-core.h`](include/ghoti.io/defiant-core/defiant-core.h) includes them all.

### Content

| I want to... | Header |
| --- | --- |
| Define a type of content, save entries, publish, schedule, go back to an old version | [`entity.h`](include/ghoti.io/defiant-core/entity.h) |
| Keep a list of entries as data, with filters, sorting and paths through references | [`viewdef.h`](include/ghoti.io/defiant-core/viewdef.h), [`viewrun.h`](include/ghoti.io/defiant-core/viewrun.h) |
| Accept uploaded files | [`upload.h`](include/ghoti.io/defiant-core/upload.h) |
| Check and save what someone typed in a form | [`form.h`](include/ghoti.io/defiant-core/form.h) |

### People and permissions

| I want to... | Header |
| --- | --- |
| Create accounts, sign people in and out | [`account.h`](include/ghoti.io/defiant-core/account.h) |
| Decide who may read or change what, and list only what they may see | [`access.h`](include/ghoti.io/defiant-core/access.h) |
| Write a rule such as "only your own articles" | [`condition.h`](include/ghoti.io/defiant-core/condition.h) |
| Encrypt personal data per person, export it, or erase it | [`subject.h`](include/ghoti.io/defiant-core/subject.h) |

### Pages

| I want to... | Header |
| --- | --- |
| Draw a page | [`render.h`](include/ghoti.io/defiant-core/render.h) |
| Write and check templates | [`template.h`](include/ghoti.io/defiant-core/template.h) |
| Arrange a page from widgets | [`layout.h`](include/ghoti.io/defiant-core/layout.h), [`structure.h`](include/ghoti.io/defiant-core/structure.h), [`region.h`](include/ghoti.io/defiant-core/region.h) |
| Build menus, tabs and breadcrumbs | [`menu.h`](include/ghoti.io/defiant-core/menu.h) |
| Serve stylesheets, scripts and images | [`asset.h`](include/ghoti.io/defiant-core/asset.h), [`siteasset.h`](include/ghoti.io/defiant-core/siteasset.h) |
| Show a message once after a redirect | [`message.h`](include/ghoti.io/defiant-core/message.h) |

### Running it

| I want to... | Header |
| --- | --- |
| Open an installation and the sites in it | [`inst.h`](include/ghoti.io/defiant-core/inst.h) |
| Add or change settings | [`settings.h`](include/ghoti.io/defiant-core/settings.h) |
| Extend Defiant with a module | [`module.h`](include/ghoti.io/defiant-core/module.h), [`relation.h`](include/ghoti.io/defiant-core/relation.h) |
| Run many requests on one thread | [`sched.h`](include/ghoti.io/defiant-core/sched.h), [`request.h`](include/ghoti.io/defiant-core/request.h) |

## More examples

### Read a rule back in plain words

A permission can carry a condition. This one covers a person's own articles:

```c
#include <ghoti.io/defiant-core/condition.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  const char * rule = "(and (= type \"site.article\") (= creator principal))";
  GDEFCORE_Condition_Error error = {.size = sizeof error};
  GDEFCORE_Condition * condition = NULL;
  if (gdefcore_condition_parse(rule, strlen(rule), &condition, &error)
      != GDEFCORE_OK) {
    fprintf(stderr, "byte %d: %s\n", (int)error.offset, error.message);
    return 1;
  }

  char * text = NULL;
  size_t length = 0;
  if (gdefcore_condition_explain(condition, &text, &length) == GDEFCORE_OK) {
    printf("%.*s\n", (int)length, text);
    gdefcore_condition_text_free(text);
  }
  gdefcore_condition_free(condition);
  return 0;
}
```

It prints `the creator is the person and the type is site.article`.

[`examples/`](examples) has two more: [`request.c`](examples/request.c) runs one
request on the scheduler, and
[`effective-config.c`](examples/effective-config.c) prints the settings a server
would start with.

## Good to know

- **Some reads skip permissions.** `gdefcore_entity_values()` and the other reads
  in `entity.h` are for your own code. For anything a visitor will see, use
  `gdefcore_access_read()` and `gdefcore_access_list()`.
- **Changes are staged, then applied together.** Nothing is stored until
  `gdefcore_changeset_apply()` succeeds. If someone else changed the same entry
  first, nothing is written, and `gdefcore_changeset_conflict()` names it.
- **Risky changes need a confirmation.** Applying a change to configuration, such
  as a type or a setting, takes the names of what it touches.
  `gdefcore_changeset_rate()` tells you whether a change is one of these.
- **Set `size` in every struct that has it.** It has to be exactly `sizeof` the
  struct, or the call is refused.
- **A catalog borrows its store.** Destroy the catalog first. Use one store from
  one thread at a time.
- **Keep the root key safe.** The 32-byte secret that opens an installation is not
  stored anywhere. Without it, the data's keys cannot be opened.
- **Erasing a person cannot be undone.** It destroys the key to their personal
  data, and restoring a backup does not bring it back.

## Learn more

- **Content:** [entities](documentation/entities.md), [views](documentation/views.md), [forms](documentation/forms.md)
- **People:** [accounts](documentation/accounts.md), [access](documentation/access.md), [conditions](documentation/conditions.md), [personal data](documentation/subjects.md)
- **Pages:** [rendering](documentation/render.md), [templates](documentation/templates.md), [layouts](documentation/layouts.md), [menus](documentation/menus.md), [assets](documentation/assets.md), [messages](documentation/messages.md)
- **Running it:** [installations and sites](documentation/tenancy.md), [settings](documentation/settings.md), [modules](documentation/modules.md), [scheduler](documentation/scheduler.md)

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Defiant Core has not had its first release, so its API can still change. The
features above work and are tested, but some parts are still missing:

- People sign in with a username and password only. There is no email, single
  sign-on or passkey login.
- Conditions cannot look at fields inside a group.
- A module is C code. There is no way to load a WebAssembly module yet.

| Platform | State |
| --- | --- |
| Linux | The main platform |
| Windows | Cross-built with MinGW and tested under Wine, not on Windows itself |
| macOS | Not tested |

## Working on Defiant Core

Defiant Core needs [CUtil](https://github.com/Ghoti-io/cutil) (threads and
memory), [Defiant Storage](https://github.com/Ghoti-io/defiant-storage),
[Security](https://github.com/Ghoti-io/security) (encryption and passwords),
[Text](https://github.com/Ghoti-io/text) (JSON and TOML), [Regex](https://github.com/Ghoti-io/regex) (field patterns),
[Lang Tang](https://github.com/Ghoti-io/lang-tang) (the template language) and
[Archive](https://github.com/Ghoti-io/archive) (backups). The tests use the memory and SQLite storage
libraries. The suite installs them for you. The
tests also need [GoogleTest](https://github.com/google/googletest).

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/defiant-core test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests and the other checks |
| `make examples` | Builds the example programs |
| `make test-asan` | Runs the tests with memory and undefined-behavior checks |
| `make test-valgrind` | Runs the tests under Valgrind (Linux only) |
| `make help` | Lists everything else |

The tests also have PostgreSQL versions, such as `make test-keystore-postgres`.
They need a server, which
[Defiant Storage Postgres](https://github.com/Ghoti-io/defiant-storage-postgres)
has a script to start. [Its guide](https://github.com/Ghoti-io/defiant-storage-postgres/blob/master/documentation/postgres.md)
lists them.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER), and [COPYING](COPYING) for
the GPL text it builds on.

Contributions are not being accepted at this time.
[CONTRIBUTING.md](CONTRIBUTING.md) says what helps instead.
