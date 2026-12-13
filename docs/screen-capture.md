# Screen capture export review

Use this checklist when reviewing an automatic export of a screen recording. Compare the output with the source at the same timestamps.

- [ ] Cursor movement alone does not cause a meaningful screen segment to disappear or create unwanted transitions.
- [ ] A menu opened for less than one second remains visible when its content is relevant; inspect its opening and closing frames.
- [ ] Pauses on a static screen retain the intended content and duration.
- [ ] A camera overlay does not obscure important content or trigger unnecessary changes; check any selected freeze or exclusion behavior.
- [ ] Joins between exported segments have no missing or duplicated frames and preserve their intended order.
- [ ] Audio is present where expected, stays synchronized across joins, and has no abrupt gaps or unintended repetition.

Record the source timestamp, expected behavior, and observed output for any mismatch.
