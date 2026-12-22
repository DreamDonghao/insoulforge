# InSoulForge dashboard UI and UX guidelines

Apply these conventions to new Vue pages and shared components under `frontend/`, changes to existing interactions, and reviews. Improve the area you touch. Existing screens may still differ and need no wholesale rewrite.

## 1. Requirements and principles

“Must” and “must not” cover correctness, state feedback, data protection, and basic accessibility. Preferences are defaults. Document specific space, business, or platform constraints that justify exceptions. Counts and dimensions are project conventions.

Prioritize a clear task, target, and consequence. Keep key choices discoverable, minimize interaction cost, prevent mistakes, and support recovery. Maintain consistency. Use visuals to clarify meaning.

## 2. Choosing components

### 2.1 Selection controls

Choose by intent and constraints before considering the component inventory.

| Intent | Preferred control | Guidance |
| --- | --- | --- |
| Compare a few choices | Radio group | Keep all labels visible, especially long labels with explanations |
| Pick one short value | Segmented control | Usually 2–4 options on one dimension that fit in full |
| Pick among many | Select | Save space when warranted |
| Search a large list | Combobox | Models, people, tools. Support no matches, clearing, and keyboard selection |
| Select multiple items | Checkboxes | Explain limits and show partial state for Select all |
| Enable immediately | Switch | Save the change immediately |
| Save a boolean with a form | Checkbox | Apply on explicit save |
| Navigate peer panels | Tabs | Switch content panels |
| Perform an action | Button | Save, add, retry. Use links for navigation |

Counts guide judgment. Two options may warrant a select in tight space. Expose short choices for comparison when possible. Never use a switch for categories such as group versus private conversation.

### 2.2 State and defaults

- Distinguish selection, deselection, disabled, and focus states with more than color.
- Preselect only common, low-risk values. Require deliberate choices for consequential decisions. Avoid enabling costly, privilege-expanding, or irreversible behavior by default.
- Update labels, hints, and validation together. Hidden fields must neither block submission nor submit conflicting values. Preserve valid input and warn before discarding substantial edits.

## 3. Page structure and hierarchy

Organize each page around one task. Put the object or purpose and primary action at the top, filters next to their lists, and row actions near their records. Prefer one prominent action per area. Separate destructive and frequent actions.

Group related fields with headings and whitespace. Keep spacing tighter inside groups. Show critical state, consequences, and requirements directly. Collapsible advanced settings are fine, but mandatory information must be available without hover. Clarify the scope of each independent Save action.

## 4. Forms and inputs

### 4.1 Labels and help

Use visible associated `label` elements and prefer `fieldset` and `legend` for groups. Placeholders supplement labels with examples. Mark required and optional inputs consistently. Show units, ranges, format, costs, and effective time where they affect decisions. Prefer familiar terms over internal identifiers.

- **Execution settings** use bold secondary group headings, separate rounded surfaces and whitespace, and faint content-width separators within a group. Use 36px numeric inputs with clear boundaries and subtle surface contrast. Show ranges on focus and errors directly. Keep boolean impact summaries visible. Offer detailed help on hover, focus, or click and dismiss with Escape. Give popovers a distinct background and border in both themes. Place unsaved status beside Save, clear it on revert or success, and retain it on failure.
- **Model settings** follow the same rows, groups, controls, focus hints, help icons, and unsaved state. Provide sufficient width for URLs, paths, and model names. Put checkboxes on the right. Move optional proxy and compatibility details such as cache keys and session IDs into help. Keep potential duplicate image charges visible. Group timeout and retry settings under request parameters. Save roles independently.
- **Reliability statistics** belong to list positions. Label a single model 请求稳定性 and multiple slots #1 请求稳定性 and so on without repeating model names. Reordering or replacing a model retains slot history. Offer 清空全部统计 when other slots have records, even for removed models.
- **Memory and context** use the same groups, single rows, 36px numeric controls, range hints, and unsaved status. Put affinity on the right. Explain mechanisms on demand while showing deletion, disablement, and possible length overruns directly.
- **OneBot settings** use the same layout and unsaved indicators. Keep service matching requirements and the running transport visible. Show the proposed transport separately until save succeeds.

### 4.2 Input behavior

Use appropriate input types. Treat user and group IDs as strings, preferably text fields with `inputmode="numeric"` for numeric entry, avoiding spinners and precision loss. Match server units, bounds, and decimal support. Trim only harmless whitespace. Preserve credentials, prompts, and scripts. Allow intermediate input states, typing, and paste.

### 4.3 Validation and submission

- Validate inputs and permissions on the server even when the client validates. Prefer blur or submission over errors on a pristine form.
- Explain the correction at the field, such as “Enter a group ID using digits only.” Use `aria-invalid` and link descriptions or errors with `aria-describedby`. Focus the first invalid field or error summary after failure. Retain input and supplement color with text.
- Prevent duplicate submission and show progress such as “Saving…”. Explain disabled actions or allow submission to surface validation.
- Use semantic forms and submit buttons. Enter inserts a newline in multiline controls.

## 5. Buttons and action labels

Use specific verbs and targets, such as “Add and enable” or “Clear conversation history”. Prefer explicit confirmation labels. Use primary, neutral secondary, and danger styles consistently. Give icon buttons accessible names and unfamiliar icons visible labels or hints. Use native buttons and links in place of clickable `div` elements. Keep row actions in predictable order and move only infrequent actions into overflow menus.

## 6. Modal dialogs

### 6.1 Scope and layout

Use dialogs for short tasks such as adding a session, renaming, confirming a clear, importing tools, or editing a built-in description. Give longer workflows, extensive settings, and tasks needing background reference their own page or sidebar. Use a dedicated custom tool editor.

Use a task title, focused body, then secondary action on the left and primary on the right. Provide a visible close control consistent with Cancel. Avoid nested modals. Let long bodies scroll while keeping titles and actions reachable.

### 6.2 Focus and dismissal

Move focus inside on opening. Prefer the first field or the safe action for dangerous confirmations. Trap Tab and Shift+Tab, block background input, and restore focus to the trigger or a suitable successor.

Use native `dialog` or fully implement modal behavior with `role="dialog"`, `aria-modal="true"`, and an associated title. ARIA alone cannot implement focus handling. Support Escape by default and route dismissal through the same unsaved-change flow. Backdrop clicks must not discard edits silently. Closing a dialog cannot imply server cancellation. Explain any temporary lock and ensure users can exit. See the [APG dialog pattern](https://www.w3.org/WAI/ARIA/apg/patterns/dialog-modal/).

## 7. Async state and feedback

Place mobile notices below the top bar within safe areas, clear of bottom navigation. Use the lower right on desktop.

| State | Response |
| --- | --- |
| Initial load | Show loading or a skeleton before considering empty state |
| Refresh | Keep data, filters, and scroll position while showing progress |
| Empty collection | Explain purpose and provide a creation path |
| No matches | Offer filter adjustment or clearing |
| Load failure | Explain and allow retry, retaining previous results |
| Submit success | Update confirmed state and optionally show brief feedback |
| Submit failure | Preserve input, distinguish uncertainty, and give a next step |
| Disconnection | Show reconnecting and warn that data may be stale |

Actionable errors must outlast brief toasts. Show pending state for immediate switches. Confirm on success or restore the confirmed value and explain failure. Prevent stale searches from overwriting current results. Clean up polling, subscriptions, and obsolete requests on departure. After timeouts, check results or use idempotency before repeating generation, sending, or billable operations.

## 8. Destructive actions and unsaved work

Confirm based on impact and prefer undo for frequent reversible operations. Always confirm logout with Cancel focused. Explain unsaved work in that dialog. Cancel makes no request. Return to login only after success. Preserve the page and input on failure.

Identify object, scope, and consequences before irreversible or broad changes. Label confirmation explicitly and keep Cancel visible. Distinguish clearing local records, recalling platform messages, disabling sessions, and deleting configuration. Offer appropriate save, discard, and continue-editing paths.

Mask credentials by default. Use an inset eye button on the right with show/hide names, tooltip, pressed state, and keyboard focus. Reserve text space. Keep secrets and tokens out of notices, logs, and error details.

## 9. Visual design and themes

### 9.1 Reuse project styles

- Use `frontend/src/style.css`, including `.btn` and `.form-input`. Centralize shared variables. Keep brand colors out of page-specific styles.
- The sidebar opens the theme page. Presets and custom HEX colors apply immediately and persist in this browser. Reset removes overrides. `src/utils/theme.ts` derives text, button, hover, selection, and focus colors from current surfaces on each mode change. Preserve independent status and chart colors.
- Compose views in `src/mobile/` and `src/desktop/`. Split views share logic under `src/shared/features/` without a mobile flag. Reuse shared components, keeping feature pages in `src/features/` and general controls in `src/components/`.
- `EnabledSwitch.vue` handles immediate enablement. The parent manages saving and failure feedback.
- `SlidingTabs.vue` uses unique `idPrefix`, a `panel` slot, and an optional vertical `aside`. Keep tablist, tab, and tabpanel associations. Use left/right horizontally and up/down for `orientation="vertical"`. Home and End move focus. Enter and Space activate. Let the parent veto switches for unsaved work.
- At 1280px and above, use a sticky left model menu with reliability statistics underneath except on presets. Return to the top on a successful switch, preserving scroll on cancellation. Narrow layouts use horizontal tabs and statistics after the form.
- Use `--bg-sidebar` throughout the surrounding header, sidebar, navigation, and footer. Separate neutral content surfaces with whitespace. Retain functional input borders, focus, selection, and table rules. Keep overview title, metrics, and memory graph in one rounded card. Collapse context estimation details behind accessible help. Keep scope, units, proportions, warnings, and an estimate-versus-billing notice visible. Let the section grow naturally.
- Prefer low shadows and `--radius-*` values of 4px for badges and checkboxes, 8px for inputs and buttons, 12px for cards, and 16px for modals. Use pill switches and circular avatars and indicators.
- Group logout, color, and mode controls in that order as compact labeled icons horizontally or vertically in a narrow sidebar. Show navigation selection with rounded fills and text emphasis. Keep keyboard outlines and omit decorative selection bars.
- On mobile logs, put scope and level together, keyword on a separate row, and give the log its own sufficiently tall scroll area for history and tracking. Order mobile home by state, four metrics, frequent actions, and details. Use compact icon lists and collapse resource, memory, and model details.
- On mobile, separate conversation lists and details. Show identity, count, and status in the list. Put switches, management, and a dedicated chat layout in details. Let the people page grow naturally, scrolling roughly four list rows locally and arranging actions in two columns. Mark the selected person with stronger fill than hover, bold name, accent text, and inset focus.
- Use native radio semantics for `.segmented-control` with text, checks, fill, and rounded borders. Use small rounded square checkboxes for deferred saves.
- Use `SelectField.vue` on both platforms. Place the themed menu below its trigger and flip upward when needed. Support combobox/listbox semantics, high contrast, arrows, Home/End, PageUp/PageDown, Escape, and first-character search. Share an external label via `aria-labelledby` or supply `aria-label`. Outline the active option and check the selected one. Theme numeric inputs and file buttons consistently. Use line SVG icons for actions and empty states.

Choose text from `--text-primary`, `--text-secondary`, and `--text-light` without reducing opacity further. Use `--primary` for accents, `--primary-strong` with `--on-primary` for filled actions, and `--success`, `--warning`, or `--danger` for status text with matching `--*-btn` backgrounds for white text. Use `--control-border`, solid `--focus-ring`, and decorative `--border` appropriately. Keep disabled session rows readable and dim only unavailable controls. After theme changes run `npm --prefix frontend test` and inspect both themes beyond the tested pairs.

### 9.2 Typography and spacing

Prefer 14px body text at 1.5 line height and 12–14px labels. Use 4, 8, 12, 16, 24, or 32px spacing, generally 16px between fields and more between groups. Use 36–44px controls and prefer at least 44px on touch screens. Keep transitions around 150–250ms. Respect `prefers-reduced-motion` and avoid flashing or dramatic movement.

Match adjacent typography and align icons. Make the whole visible control clickable. Wrap long names, URLs, and errors or make full values accessible after truncation. Verify actual background contrast in both themes, including secondary help text.

## 10. Responsive design and accessibility

- Keep tasks usable at zoom and all widths. At up to 760px use dedicated mobile views with Home, Conversations, People, and Settings. Detail pages have Back instead of bottom navigation. Preserve unsaved guards. Prefer 44px targets, at least 16px input text, reduced padding, single-column forms, wrapping buttons, and dialogs within the viewport.
- At 1100px and up, fit lists and top tabs to the content area. Wrap headings, values, and long names. Size session actions by content on one line where possible. Allow local horizontal scrolling on narrow layouts without clipping or page overflow.
- Support every action by keyboard in reading order. Keep focus visible and unobscured. Avoid positive `tabindex` and replace outlines only with equally clear styles.
- Require 4.5:1 for normal text including 14px body and 3:1 for qualifying large text. Check required boundaries and focus indicators. Aim for at least 24×24 CSS pixels, subject to spacing and inline exceptions. Prefer 44px on touch devices.
- Supplement color with text, symbols, or shapes. Use `role="status"` for updates and `role="alert"` for urgent errors without duplicate announcements or alerting entire live logs.

See [WCAG 1.4.3](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html), [1.4.11](https://www.w3.org/WAI/WCAG22/Understanding/non-text-contrast.html), and [2.5.8](https://www.w3.org/WAI/WCAG22/Understanding/target-size-minimum.html). These checks alone do not establish full conformance.

## 11. Example design for adding a conversation

```text
Add conversation                              ×
Type
[ Group ] [ Private ✓ ]
User ID
[ Enter the recipient's user ID               ]
New messages will be handled as private chat.
                 [ Cancel ] [ Add and enable ]
```

Use segmented radio choices. Default only when the entry point justifies it. Change the label and help between group ID and user ID. Show “Adding…” and prevent duplicates. Focus validation errors, retain input on failure, and update the list and actual state on success. Apply all modal and focus rules.

## 12. Development and review checklist

Mark unrelated checks inapplicable. Documentation-only changes need no frontend build.

- [ ] Compare short choices directly and match controls to intent.
- [ ] Check labels, units, scope, effect timing, consequences, defaults, and conditional validation.
- [ ] Distinguish primary and secondary actions with specific text.
- [ ] Exercise loading, empty, filtered, successful, failed, delayed, repeated, and stale requests.
- [ ] Preserve input and guard against accidental dismissal.
- [ ] Check keyboard completion and dialog focus entry, containment, and restoration.
- [ ] Check both themes, narrow screens, long text, zoom, contrast, error associations, and target sizes.
- [ ] Reuse project controls and explain deviations.
- [ ] For implementation changes, run relevant type checks, builds, and interaction checks. Automate regression-prone validation, request state, and data retention.

## 13. References

Project-specific quantities and behavior follow this guide. For design background see [GOV.UK components](https://design-system.service.gov.uk/components/), [radios](https://design-system.service.gov.uk/components/radios/), [WAI forms](https://www.w3.org/WAI/tutorials/forms/), [APG dialogs](https://www.w3.org/WAI/ARIA/apg/patterns/dialog-modal/), and [WCAG 2.2](https://www.w3.org/TR/WCAG22/).
