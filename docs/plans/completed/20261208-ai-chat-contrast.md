# AI assistant chat: text contrast and theme switch (issue #4249)

## Overview

The AI assistant chat (AI perspective main view and the header chat area, desktop and web)
shows dark text on dark bubbles with the "Dark [built-in]" theme, and a switch to another theme
does not reach an open chat. The fix derives the bubble text and the question/status text in the
chat page from the theme background it sits on, and re-renders an open chat when the theme changes.

Client-only change (management console, shared `src/main` code). No server, client library,
NXCP, WebAPI or DB schema impact.

## Context (from discovery)

- `AiAssistantChatWidget.initializeHtmlTemplate()` writes the CSS into `chatContent` once, from
  the constructor and from `clearChat()`. `updateBrowserContent()` sends the whole builder to
  `Browser.setText()` on every update.
- `.bubble { color: #202020 }` is hardcoded. `AiAssistant.UserMessage` / `AiAssistant.AssistantMessage`
  give the bubble background; their foreground is the bubble border. 88e2a8260b introduced the
  themed border (the unused SWT `MessageBubble` uses the foreground the same way); this meaning
  stays.
- Question card (`#f8f9fa`, header `#0d6efd`, context `#e9ecef`, timer `#6c757d`) and
  `.function-status` (`#555`) are hardcoded for light backgrounds. `.question-answered` has
  `opacity: 0.6`. The body has no text colour; `AiAssistant.ChatView` has no foreground.
- `ThemesPage.applyChanges()` (rwt and swt) sets `CurrentTheme` and then calls
  `ThemeEngine.reload()`. `Memento.set()` fires `onPropertyChange()` also for an equal value, and
  both `PreferenceStore` implementations notify listeners inline on the calling (UI) thread.
  `ThemesPage` can save edited colours under the active theme name.
- `ColorConverter.selectTextColorByBackgroundColor(Color, ColorCache)` already picks black or
  white by WCAG relative luminance (L > 0.179 → black). It is the existing text-colour selector,
  so the chat uses it. `isDarkColor()` (CIELAB L* < 50, i.e. Y < 0.184) gives practically the same
  split; both pick black on #777777 (4.7:1, where the current `#202020` gives 3.6:1).
  `ConnectorLabel` and `GeoLinkRenderer` (map link labels) also use the selector.
- The chat Markdown renderer enables `TaskListItemsExtension` (`<input type=checkbox disabled>`).
- nxmc has no unit-test tree; verification is a compile of both profiles plus manual checks.

## Decisions

- Text colours derived from backgrounds; no new theme elements and no change to
  `DefaultLightTheme`, `DefaultDarkTheme` or custom XML themes. Rejected: making the element
  foreground the text colour (breaks custom themes that set it as a border: the light default
  (192,192,192) would become text on white), and new `.Text` elements (more theme surface; would
  still need the luminance fallback).
- An open chat re-renders at once on a theme change through the existing `PreferenceStore`
  listener; no new `ThemeEngine` API.
- A re-render scrolls to the bottom, as every chat update already does. Accepted.
- The pre-existing nested `function-status` div offset edge case in replace/remove is out of
  scope.
- Fix lands on master and is cherry-picked to stable-7.0 (reporter runs 7.0.6), milestone 7.1.0.

## Implementation Steps

### Task 1: Derive chat text colours from theme backgrounds

Layers: UI (nxmc shared code).

`ColorConverter` gets an `RGB → RGB` variant of the luminance selection; the existing
`Color` overload delegates to it, so the formula stays in one place (map link labels keep their
colours). CSS rules in the chat page:

- `:root { color-scheme: light | dark }` chosen by the same luminance test on the
  `AiAssistant.ChatView` background, so the scrollbar and the task-list checkboxes follow the
  theme.

- `body`: background `AiAssistant.ChatView`, text colour from that background.
- `.user-bubble` / `.assistant-bubble`: background and border as now, `color` from the bubble
  background; `.bubble` loses `color: #202020`.
- `.question-card`: assistant bubble background and its text colour; the blue 2px border stays.
- `.question-header`: inherits the colour (stays bold). `.question-context`: background
  `rgba(127,127,127,0.15)`, text inherited.
- `.question-timer`, `.function-status`: inherit the colour, `opacity: 0.7` like `.sender`.
- `.question-answered .question-timer { opacity: 1; }`: without it the "Answered"/"Expired"
  label under the card's 0.6 opacity drops to about 3.1:1 (Light) and 3.8:1 (Dark).
- Links in bubbles: `color: inherit; text-decoration: underline`.
- Answer buttons (white on green/red/blue): unchanged.

Commit: `AI assistant chat text colours follow theme backgrounds (issue #4249)`.

- [x] RGB luminance variant in `ColorConverter`, existing overload delegates to it
- [x] chat CSS uses derived text colours as listed above; no hardcoded text colour on a theme background remains
- [x] desktop and web profiles compile (see Verification)

### Task 2: Build the chat page head per render and re-render on theme change

Layers: UI (nxmc shared code).

- `chatContent` holds only the message HTML (bubbles, question cards with their inline
  `startQuestionTimer(id, deadline)` script). `initializeHtmlTemplate()` is removed.
  `updateBrowserContent()` builds doctype, `<head>` with the CSS from the current `ThemeEngine`
  values, the fixed script (`answerQuestion`, `startQuestionTimer`), and wraps `chatContent` in
  `<body><div id='chat-container'>…</div></body></html>`.
- `addThinkingMessage()`, `insertMessageHtml()` and `displayQuestion()` append instead of
  inserting before the trailer. The offset-based edits (tool status, `updateMessage()`,
  `removeMessage()`, `markQuestionAnswered()`) already search the same builder and stay.
- `clearChat()`: only the `initializeHtmlTemplate()` call goes; it still empties the builder,
  clears the export history, adds the welcome message, resets `lastSentContext` and the context
  usage.
- `prepareMessageText()` error fallback loses its stray `</div></body></html>`.
- The constructor registers a `PreferenceStore` listener that reacts to property `CurrentTheme`
  (name only, not value, so a re-save of the active theme with new colours also re-renders). It
  queues `updateBrowserContent()` with `getDisplay().asyncExec()` so it runs after
  `ThemeEngine.reload()`; the disposed check is inside the runnable. The dispose listener removes
  the preference listener.

Commit: `AI assistant chat applies theme changes immediately (issue #4249)`.

- [x] page head built per render; message insertion points append; `clearChat()` behaviour otherwise unchanged
- [x] `CurrentTheme` listener re-renders an open chat and is removed on dispose
- [x] desktop and web profiles compile (see Verification)

## Verification

Gate for each task (after `netxms-base` and `netxms-client` are installed at the branch's
version: 7.1-SNAPSHOT on master, 7.0-SNAPSHOT on stable-7.0):

```bash
mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone
mvn -f src/client/nxmc/java/pom.xml clean package -Pweb
```

Manual checks, desktop client and web client (`jetty:run -Pweb`), against a server with an AI
provider configured:

Task 1 (theme selected first, then a new or cleared chat; an immediate switch is Task 2):

- Light and Dark built-in themes: user and assistant bubbles, sender labels, a Markdown answer
  with a link, a list, a task list and code, the tool-call status spinner, all readable; the
  scrollbar and task-list checkboxes follow the theme.
- Question card: live (countdown, buttons), answered ("Answered" label), expired.
- Network map and geo map: named proxy or tunnel links with a light and a dark line colour (only
  their centre label takes the line colour as background and reaches the selector): centre label
  text colour unchanged.

Task 2:

- Switch theme with an open chat (AI perspective and header chat area) that has an answered
  question card: the chat changes at once.
- Switch theme with a live question: the countdown keeps its deadline, and an answer is accepted
  once.
- Switch theme while "Thinking..." or the tool spinner shows: the reply replaces the placeholder
  in place, no duplicate bubble.
- With a custom theme active: Edit, set the assistant bubble background to #777777, keep the
  name, then Apply in the preference page: the open chat changes, text on that bubble is black,
  the theme-defined border is unchanged.
- Close the header chat area (its close button disposes the widget; the AI perspective view
  cannot be closed), then switch theme: no exception in the log, the still-open perspective chat
  changes; reopen the header chat: it uses the new theme.
- Clear chat: only the welcome bubble remains and Export produces no file; send a new message,
  export: the pre-clear exchange is absent.
- By inspection: the `prepareMessageText()` exception return ends at `</code>` (an ordinary
  Markdown answer exercises only the success path).

## Post-Completion

- Cherry-pick both commits to stable-7.0 in task order; either may need a small conflict fix.
  Drift on stable-7.0: the status CSS comment in the template is `// Function call status styles`
  (Task 1), the tool-status method is `updateFunctionStatus()`, `notificationHandler()` uses a
  different notification constant and `AiFunctionCall` (Task 2 context). Keep the stable names.
  `ColorConverter` is identical. Compile both profiles again against 7.0-SNAPSHOT.
- Set milestone 7.1.0 on issue #4249.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |
| 2 | claude | codex |
