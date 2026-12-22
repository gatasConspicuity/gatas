import { El } from "@frameable/el";
import store from "./store";
import { compactConfig, splitConfig } from "./configini.mjs";

class ConfigurationEditor extends El {
  created() {
    this.state = this.$observable({
      hardwareText: "",
      softwareText: "",
      activeEditor: "software",
      error: "",
      pending: true,
      dirty: false,
    });
  }

  async mounted() {
    try {
      const sections = splitConfig(await store.downloadConfig(), store.availableHardware.map(item => item.hardware));
      this.state.hardwareText = sections.hardware;
      this.state.softwareText = sections.software;
    } catch (error) {
      this.state.error = error.message;
    } finally {
      this.state.pending = false;
    }
  }

  unmounted() {
    store.state.configurationEditorOpen = false;
  }

  _selectEditor(editor) {
    const text = editor === "hardware" ? this.state.hardwareText : this.state.softwareText;
    this.shadowRoot.querySelector("#configuration-editor-text").value = text;
    this.state.activeEditor = editor;
  }

  _onInput(event) {
    const key = this.state.activeEditor === "hardware" ? "hardwareText" : "softwareText";
    this.state[key] = event.target.value;
    this.state.dirty = true;
    store.state.configurationEditorOpen = true;
  }

  async _save() {
    this.state.pending = true;
    this.state.error = "";
    try {
      const config = compactConfig(`${this.state.softwareText}\n${this.state.hardwareText}`);
      await store.uploadConfig(config);
      this.state.dirty = false;
      store.state.configurationEditorOpen = false;
      this.state.error = "Configuration applied. Use Flash to save it permanently.";
    } catch (error) {
      this.state.error = error.message;
    } finally {
      this.state.pending = false;
    }
  }

  render(html) {
    const hardware = this.state.activeEditor === "hardware";
    const text = hardware ? this.state.hardwareText : this.state.softwareText;
    const label = hardware ? "Hardware configuration (INI)" : "Software settings (INI)";
    return html`<section class="page-section">
      <header><h2>Edit configuration</h2><p>Edit hardware wiring or software settings. Both are stored in the same device configuration.</p></header>
      <div class="form-actions form-actions--2" aria-label="Configuration editor">
        <button type="button" class="${hardware ? "secondary" : ""}" aria-pressed="${!hardware}" onclick=${() => this._selectEditor("software")}>Software settings</button>
        <button type="button" class="${hardware ? "" : "secondary"}" aria-pressed="${hardware}" onclick=${() => this._selectEditor("hardware")}>Hardware</button>
      </div>
      <label for="configuration-editor-text">${label}</label>
      <textarea id="configuration-editor-text" rows="28" spellcheck="false" style="font-family: monospace; white-space: pre;" oninput=${this._onInput} ${this.state.pending ? "disabled" : ""}>${text}</textarea>
      ${this.state.error ? html`<p role="status">${this.state.error}</p>` : ""}
      <footer class="app-modal__actions">
        <button type="button" onclick=${this._save} ${this.state.pending || !this.state.dirty ? "disabled" : ""}>Apply configuration</button>
        <button type="button" class="secondary" onclick=${() => { window.location.hash = "actions"; }}>Back to actions</button>
      </footer>
    </section>`;
  }
}

customElements.define("configuration-editor", ConfigurationEditor);
