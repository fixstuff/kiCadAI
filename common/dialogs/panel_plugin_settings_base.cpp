///////////////////////////////////////////////////////////////////////////
// C++ code generated with wxFormBuilder (version 4.2.1-0-g80c4cb6)
// http://www.wxformbuilder.org/
//
// PLEASE DO *NOT* EDIT THIS FILE!
///////////////////////////////////////////////////////////////////////////

#include "panel_plugin_settings_base.h"

///////////////////////////////////////////////////////////////////////////

PANEL_PLUGIN_SETTINGS_BASE::PANEL_PLUGIN_SETTINGS_BASE( wxWindow* parent, wxWindowID id, const wxPoint& pos, const wxSize& size, long style, const wxString& name ) : RESETTABLE_PANEL( parent, id, pos, size, style, name )
{
	wxBoxSizer* bPanelSizer;
	bPanelSizer = new wxBoxSizer( wxVERTICAL );

	apiLabel = new wxStaticText( this, wxID_ANY, _("KiCad API"), wxDefaultPosition, wxDefaultSize, 0 );
	apiLabel->Wrap( -1 );
	bPanelSizer->Add( apiLabel, 0, wxTOP|wxRIGHT|wxLEFT, 13 );

	m_staticline1 = new wxStaticLine( this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLI_HORIZONTAL );
	bPanelSizer->Add( m_staticline1, 0, wxEXPAND|wxTOP|wxBOTTOM, 2 );

	wxBoxSizer* apiBox;
	apiBox = new wxBoxSizer( wxVERTICAL );

	m_staticText3 = new wxStaticText( this, wxID_ANY, _("When the KiCad API is enabled, plugins and other software running on this computer can connect to KiCad."), wxDefaultPosition, wxDefaultSize, 0 );
	m_staticText3->Wrap( -1 );
	apiBox->Add( m_staticText3, 0, wxALL, 5 );

	m_cbEnableApi = new wxCheckBox( this, wxID_ANY, _("Enable KiCad API"), wxDefaultPosition, wxDefaultSize, 0 );
	m_cbEnableApi->SetToolTip( _("Enable the KiCad API.  Doing so will allow third-party software running on your computer to access KiCad.") );

	apiBox->Add( m_cbEnableApi, 0, wxALL, 5 );


	bPanelSizer->Add( apiBox, 0, wxEXPAND|wxALL, 5 );


	bPanelSizer->Add( 0, 15, 0, wxEXPAND, 5 );

	mcpLabel = new wxStaticText( this, wxID_ANY, _("MCP Server"), wxDefaultPosition, wxDefaultSize, 0 );
	mcpLabel->Wrap( -1 );
	bPanelSizer->Add( mcpLabel, 0, wxTOP|wxRIGHT|wxLEFT, 13 );

	m_staticline3 = new wxStaticLine( this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLI_HORIZONTAL );
	bPanelSizer->Add( m_staticline3, 0, wxEXPAND|wxTOP|wxBOTTOM, 2 );

	wxBoxSizer* mcpBox;
	mcpBox = new wxBoxSizer( wxVERTICAL );

	m_stMcpHelp = new wxStaticText( this, wxID_ANY, _("When the MCP server is enabled, AI assistants running on this computer (such as Claude Code) can drive the open editors through the Model Context Protocol.  It listens on 127.0.0.1 only."), wxDefaultPosition, wxDefaultSize, 0 );
	m_stMcpHelp->Wrap( -1 );
	mcpBox->Add( m_stMcpHelp, 0, wxALL, 5 );

	wxBoxSizer* bSizerMcp;
	bSizerMcp = new wxBoxSizer( wxHORIZONTAL );

	m_cbEnableMcp = new wxCheckBox( this, wxID_ANY, _("Enable MCP server"), wxDefaultPosition, wxDefaultSize, 0 );
	m_cbEnableMcp->SetToolTip( _("Serve the Model Context Protocol on a loopback port so AI tools on this computer can act on the open editors.") );

	bSizerMcp->Add( m_cbEnableMcp, 0, wxALIGN_CENTER_VERTICAL|wxALL, 5 );


	bSizerMcp->Add( 20, 0, 0, wxEXPAND, 5 );

	m_stMcpPort = new wxStaticText( this, wxID_ANY, _("Port:"), wxDefaultPosition, wxDefaultSize, 0 );
	m_stMcpPort->Wrap( -1 );
	bSizerMcp->Add( m_stMcpPort, 0, wxALIGN_CENTER_VERTICAL|wxALL, 5 );

	m_spinMcpPort = new wxSpinCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1024, 65535, 8380 );
	bSizerMcp->Add( m_spinMcpPort, 0, wxALIGN_CENTER_VERTICAL|wxALL, 5 );


	mcpBox->Add( bSizerMcp, 0, wxEXPAND, 5 );

	m_stMcpStatus = new wxStaticText( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, 0 );
	m_stMcpStatus->Wrap( -1 );
	mcpBox->Add( m_stMcpStatus, 0, wxALL, 5 );

	m_stMcpRegister = new wxStaticText( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, 0 );
	m_stMcpRegister->Wrap( -1 );
	mcpBox->Add( m_stMcpRegister, 0, wxALL, 5 );


	bPanelSizer->Add( mcpBox, 0, wxEXPAND|wxALL, 5 );


	bPanelSizer->Add( 0, 15, 0, wxEXPAND, 5 );

	pythonLabel = new wxStaticText( this, wxID_ANY, _("Python Interpreter"), wxDefaultPosition, wxDefaultSize, 0 );
	pythonLabel->Wrap( -1 );
	bPanelSizer->Add( pythonLabel, 0, wxTOP|wxRIGHT|wxLEFT, 13 );

	m_staticline2 = new wxStaticLine( this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLI_HORIZONTAL );
	bPanelSizer->Add( m_staticline2, 0, wxEXPAND|wxTOP|wxBOTTOM, 2 );

	wxBoxSizer* pythonBox;
	pythonBox = new wxBoxSizer( wxVERTICAL );

	wxBoxSizer* bSizer4;
	bSizer4 = new wxBoxSizer( wxHORIZONTAL );

	m_staticText2 = new wxStaticText( this, wxID_ANY, _("Path to Python interpreter:"), wxDefaultPosition, wxDefaultSize, 0 );
	m_staticText2->Wrap( -1 );
	bSizer4->Add( m_staticText2, 0, wxALIGN_CENTER_VERTICAL|wxALL, 5 );

	m_pickerPythonInterpreter = new wxFilePickerCtrl( this, wxID_ANY, wxEmptyString, _("Select the path to a Python interpreter"), _("*.*"), wxDefaultPosition, wxDefaultSize, wxFLP_DEFAULT_STYLE|wxFLP_USE_TEXTCTRL );
	bSizer4->Add( m_pickerPythonInterpreter, 1, wxALIGN_CENTER_VERTICAL|wxALL, 5 );

	m_btnDetectAutomatically = new wxButton( this, wxID_ANY, _("Detect Automatically"), wxDefaultPosition, wxDefaultSize, 0 );
	bSizer4->Add( m_btnDetectAutomatically, 0, wxALIGN_CENTER_VERTICAL|wxALL, 5 );


	pythonBox->Add( bSizer4, 0, wxEXPAND, 5 );

	m_stPythonStatus = new wxStaticText( this, wxID_ANY, _("No Python interpreter chosen; external Python plugins will not be available"), wxDefaultPosition, wxDefaultSize, 0 );
	m_stPythonStatus->Wrap( -1 );
	m_stPythonStatus->SetToolTip( _("Python interpreter status") );

	pythonBox->Add( m_stPythonStatus, 0, wxALL, 5 );

	m_stApiStatus = new wxStaticText( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, 0 );
	m_stApiStatus->Wrap( -1 );
	pythonBox->Add( m_stApiStatus, 0, wxALL, 5 );


	bPanelSizer->Add( pythonBox, 1, wxEXPAND|wxALL, 5 );


	this->SetSizer( bPanelSizer );
	this->Layout();
	bPanelSizer->Fit( this );

	// Connect Events
	m_cbEnableApi->Connect( wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnEnableApiChecked ), NULL, this );
	m_cbEnableMcp->Connect( wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnEnableMcpChecked ), NULL, this );
	m_spinMcpPort->Connect( wxEVT_COMMAND_SPINCTRL_UPDATED, wxSpinEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnMcpPortChanged ), NULL, this );
	m_pickerPythonInterpreter->Connect( wxEVT_COMMAND_FILEPICKER_CHANGED, wxFileDirPickerEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnPythonInterpreterChanged ), NULL, this );
	m_btnDetectAutomatically->Connect( wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnBtnDetectAutomaticallyClicked ), NULL, this );
}

PANEL_PLUGIN_SETTINGS_BASE::~PANEL_PLUGIN_SETTINGS_BASE()
{
	// Disconnect Events
	m_cbEnableApi->Disconnect( wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnEnableApiChecked ), NULL, this );
	m_cbEnableMcp->Disconnect( wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnEnableMcpChecked ), NULL, this );
	m_spinMcpPort->Disconnect( wxEVT_COMMAND_SPINCTRL_UPDATED, wxSpinEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnMcpPortChanged ), NULL, this );
	m_pickerPythonInterpreter->Disconnect( wxEVT_COMMAND_FILEPICKER_CHANGED, wxFileDirPickerEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnPythonInterpreterChanged ), NULL, this );
	m_btnDetectAutomatically->Disconnect( wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler( PANEL_PLUGIN_SETTINGS_BASE::OnBtnDetectAutomaticallyClicked ), NULL, this );

}
