@echo off
rem SiN VR hand pose tool. Optional: the game folder, if not the default Steam one.
rem   hand_pose_tool.bat "D:\Games\SiN Episodes Emergence"
rem Needs Python 3 with Pillow (pip install pillow).
python "%~dp0hand_pose_tool.py" %*
if errorlevel 1 pause
