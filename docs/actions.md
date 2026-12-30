# Input actions in the editor

An action names an intent, such as **Slide right**. Bind keyboard or gamepad buttons to that action, then tell a physics body how to respond. Multiple buttons can control the same action. Multiple bodies can use it with different directions or strengths.

## Name and bind an action

1. Open **File > Input actions…**, search for **Input actions** with **Ctrl + P**, or use **Input actions…** under a selected object's **Input responses**.
2. Select **Add action**. Enter a unique name like **Slide right**.
3. Choose **Add binding**. Search **Keyboard** for **right** and press Enter to add **Right arrow**.
4. Choose **Add binding** again. Select **Gamepad**, search for **right** and choose **D-pad right**. The list works without a connected controller.
5. Select **Apply** to keep the whole draft as one undo step. Use **Ctrl + S** to save the scene.

Tab and Shift + Tab move between controls. Up and Down browse search results. Escape dismisses the button picker or cancels an active name edit. Cancel discards the entire draft.

One button can control several actions. The dialog names the actions that share a binding. Within one action, a button can appear only once. Remove an individual binding to stop using it. An action without bindings remains available to [runtime code](input-map.md).

Renaming an action keeps its linked responses. The dialog lists the objects using the selected action, including hidden and inactive objects. A lock on any of them protects that action from changes. To edit it, close the dialog, select the locked object and press **Ctrl + L**. To delete an action, remove or reassign its responses first.

## Connect a body

Select one object in Scene or Physics. Under **Physics body**, set **Motion** to **Dynamic**. Press **Ctrl + P** and choose **Show input responses** to jump to the controls. Choose **Add response**, select an action and choose how the body responds.

| Response | Vector | Effect |
| --- | --- | --- |
| Accelerate while held | m/s² | Adds acceleration each physics tick while at least one assigned button is down. |
| Change velocity on press | m/s | Adds to velocity when the first assigned button goes down. |
| Change velocity on release | m/s | Adds to velocity when the last assigned button comes up. |

Drag a component or Ctrl + click to type. Values are signed and use world axes. A new response starts at zero. In 2D and 2.5D only X and Y participate. Any Z value stays in the scene for a return to 3D.

The numbered selector switches between existing responses. A body can use each action and response type together once. Assigning a different action keeps the trigger and units. If a pairing is taken, the menu disables it. Choose a different response first, or add a new response. **Remove** deletes only the displayed response. A non-dynamic or disabled object retains its responses without acting on them.

For a simple calibration, use a dynamic body at rest with zero gravity, damping and contacts. Set **Accelerate while held** to +4 on X. Holding the right arrow for 30 ticks at 120 Hz adds 1 m/s. Separately, try +2 on press and −0.5 on release with no held acceleration. Press the right arrow, then the D-pad. Releasing only one button keeps the velocity at 2 m/s. Releasing the last one brings it to 1.5 m/s.

## Simulation and limits

**F5** starts or stops a simulation on a working copy. **F6** pauses or resumes and **F7** advances one paused tick. Use F6 when Space is assigned to an action. Editing a name uses normal text input. Sequence playback ignores action responses.

In a portable Simulation, bound controls take priority over player shortcuts. Use **F6** in place of Space, **F7** in place of Right arrow, **F8** in place of M to mute and **F9** in place of R to restart. The binding list shows the alternate key beside each of these controls.

The scene supports 128 actions. Each has a unique printable UTF-8 name up to 64 bytes and up to eight digital bindings. A body can hold 32 responses and the scene can hold 65,536 in total. Each vector component is limited to ±10,000 in the displayed units. See [digital input](input-map.md) for the button catalog and [action responses](responses.md) for exact tick behavior.
